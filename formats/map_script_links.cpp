#include "formats/map_script_links.hpp"
#include "formats/map_audio_entities.hpp"
#include "formats/map_entity_io.hpp"
#include "formats/map_entity_output.hpp"
#include "formats/map_scripts.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/rb_profile.hpp"
#include "foundation/squirrel_compile.hpp"
#include "modules/ReWire/script_api.hpp"
#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace rsr::map::script_links
{
namespace
{
namespace fs = std::filesystem;
using script_api::Piece;
using Names = std::unordered_map<std::string, std::string>;

enum class Role : unsigned char
{
    Classname,
    EditorClass,
    ScriptName,
    TargetName,
    Input,
    Output,
    Signal,
    Flag,
    Remote,
    NetVar,
    Command,
    Count
};
constexpr const char *kRoleKeys[] = {"classname", "editorclass", "script_name", "targetname", "input",  "output",
                                     "signal",    "flag",        "remote",      "netvar",     "command"};
constexpr const char *kRoleWords[] = {"classname",       "editor class",     "script name",    "targetname",
                                      "input",           "output",           "signal",         "flag",
                                      "remote function", "network variable", "client command"};
static_assert(std::size(kRoleKeys) == std::size_t(Role::Count) && std::size(kRoleWords) == std::size_t(Role::Count));
enum class Does : unsigned char
{
    Finds,
    Handles,
    Creates,
    Gives,
    Removes,
    Registers,
    Sends,
    Waits,
    Uses,
    Compares, // not in the profile: a comparison with a name method
    Count
};
constexpr const char *kDoesKeys[] = {"finds",     "handles", "creates", "gives", "removes",
                                     "registers", "sends",   "waits",   "uses"};
bool names_entities(Role r)
{
    return r <= Role::TargetName;
}
Section section_of(Role r)
{
    switch (r)
    {
    case Role::Input:
    case Role::Output:
        return Section::Outputs;
    case Role::Signal:
    case Role::Flag:
        return Section::Signals;
    case Role::Remote:
    case Role::NetVar:
    case Role::Command:
        return Section::Network;
    default:
        return Section::Entities;
    }
}
std::string action_text(Role r, Does d)
{
    const std::string what = kRoleWords[std::size_t(r)];
    switch (d)
    {
    case Does::Finds:
        return "Find by " + what;
    case Does::Handles:
        return names_entities(r) ? "Handle by " + what : r == Role::Output ? "On output" : "Watch " + what;
    case Does::Creates:
        return "Create entity";
    case Does::Gives:
        return "Set " + what;
    case Does::Removes:
        return "Keep out of the map";
    case Does::Registers:
        return r == Role::Command ? "Handle " + what : "Register " + what;
    case Does::Sends:
        return r == Role::NetVar || r == Role::Flag ? "Change " + what
               : r == Role::Remote                  ? "Call " + what
               : r == Role::Input                   ? "Fire input"
               : r == Role::TargetName              ? "Fire at targetname"
                                                    : "Send " + what;
    case Does::Waits:
        return r == Role::Flag ? "Read flag" : "Wait for " + what;
    case Does::Compares:
        return "Compare " + what;
    default:
        return r == Role::Output ? "Disconnect output" : "Read " + what;
    }
}
std::string lower(std::string_view s)
{
    std::string out(s);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    return out;
}

struct Use
{
    Role role;
    Does does;
    bool one = false, wildcard = false, optional = false;
    bool operator==(const Use &) const = default;
};
struct Contract
{
    std::map<int, std::vector<Use>> args, method_args;
    bool rest = false;
    const std::vector<Use> *uses(bool member, int i) const
    {
        const auto &from = member ? method_args : args;
        if (const auto it = from.find(i); it != from.end())
            return &it->second;
        return rest && !from.empty() && i > from.rbegin()->first ? &from.rbegin()->second : nullptr;
    }
    bool add(int i, const Use &u)
    {
        auto &list = args[i];
        if (std::ranges::find(list, u) != list.end())
            return false;
        list.push_back(u);
        return true;
    }
};
struct Profile
{
    std::unordered_map<std::string, Contract> functions;
    std::map<std::string, Role> handler_parameters, name_methods, entity_keys;
    std::unordered_set<std::string> words;
    std::string flag_key;
};
template <std::size_t N> int index_of(const char *const (&keys)[N], std::string_view key)
{
    for (std::size_t i = 0; i < N; ++i)
        if (key == keys[i])
            return int(i);
    throw std::runtime_error("script-links.json names \"" + std::string(key) + "\", which is not known");
}
const Profile &profile()
{
    static const Profile p = [] {
        const auto *doc = rb_profile_json("rebuild/script-links.json");
        if (!doc || !doc->IsObject() || rb_profile::text(*doc, "schema") != "resource-script-links-v1")
            throw std::runtime_error("foundation/profiles/rebuild/script-links.json is missing or not readable");
        Profile out;
        const auto roles = [&](const rapidjson::Value &from, std::map<std::string, Role> &to) {
            for (const auto &m : from.GetObject())
                if (std::string_view(m.name.GetString()) != "about")
                    to[m.name.GetString()] = Role(index_of(kRoleKeys, m.value.GetString()));
        };
        const auto flag = [](const rapidjson::Value &v, const char *key) {
            const auto it = v.FindMember(key);
            return it != v.MemberEnd() && it->value.IsBool() && it->value.GetBool();
        };
        for (const auto &row : (*doc)["functions"].GetArray())
        {
            Contract c;
            c.rest = flag(row, "rest");
            const auto does = Does(index_of(kDoesKeys, row["does"].GetString()));
            for (const auto &[key, to] : {std::pair{"args", &c.args}, std::pair{"method_args", &c.method_args}})
                if (const auto it = row.FindMember(key); it != row.MemberEnd())
                    for (const auto &m : it->value.GetObject())
                        (*to)[std::stoi(m.name.GetString())].push_back(
                            {Role(index_of(kRoleKeys, m.value.GetString())), does, flag(row, "exactly_one"),
                             flag(row, "wildcard"), flag(row, "optional")});
            for (const auto &name : row["names"].GetArray())
                out.functions[name.GetString()] = c;
        }
        roles((*doc)["handler_parameters"], out.handler_parameters);
        roles((*doc)["name_methods"], out.name_methods);
        roles((*doc)["entity_key_references"], out.entity_keys);
        for (const auto &w : (*doc)["language_words"].GetArray())
            out.words.insert(w.GetString());
        out.flag_key = (*doc)["flag_key_word"].GetString();
        return out;
    }();
    return p;
}

struct Param
{
    std::string name;
    bool function = false, text = false;
};
struct Local
{
    int writes = 0;
    std::size_t first = 0, last = 0; // the value, when it is written once
    bool loop = false;               // the value is the list a foreach runs over
};
struct Function
{
    std::string name;
    std::size_t first = 0, last = 0, line = 0;
    std::size_t body = 0, end = 0; // pieces of the braces, equal without a body
    bool global = false;
    std::vector<Param> params;
    std::unordered_map<std::string, Local> locals;
    Contract contract;
    int param(std::string_view n) const
    {
        for (std::size_t i = 0; i < params.size(); ++i)
            if (params[i].name == n)
                return int(i);
        return -1;
    }
};
struct Value
{
    std::vector<std::string> texts; // every text it can be; empty when it is not known
    int param = -1;                 // it is this parameter of the function around it
};
struct Argument
{
    std::size_t first = 0, last = 0;
    Value value;
};
struct Call
{
    std::size_t name = 0, open = 0;
    bool member = false;
    int function = -1; // the function it stands in
    std::vector<Argument> args;
};
struct Source
{
    std::string name, realm, text;
    int document = -1;
    fs::path file;
};
// One script as one VM compiles it.
struct Unit
{
    const Source *source = nullptr;
    std::vector<Piece> pieces;
    std::vector<std::size_t> match; // the bracket that belongs to a bracket, else SIZE_MAX
    std::vector<Function> functions;
    std::unordered_map<std::string, int> named; // function by name
    Names constants;                            // of this file
    Names global_constants;
    std::unordered_set<std::string> top_names;
    std::vector<Call> calls;
    std::unordered_map<std::size_t, std::size_t> call_at; // by the piece of the name

    std::string_view text(std::size_t i) const
    {
        return i < pieces.size()
                   ? std::string_view(source->text).substr(pieces[i].first, pieces[i].last - pieces[i].first)
                   : std::string_view{};
    }
    bool name(std::size_t i) const { return i < pieces.size() && pieces[i].kind == Piece::Name; }
    Place place(std::size_t i) const
    {
        return {source->document, source->file, source->name, pieces[i].first, pieces[i].last, int(pieces[i].line) + 1};
    }
};
std::string unquote(std::string_view s)
{
    std::string out;
    if (s.size() >= 2)
        s = s.substr(1, s.size() - 2);
    for (std::size_t i = 0; i < s.size(); ++i)
    {
        if (s[i] != '\\' || i + 1 == s.size())
        {
            out += s[i];
            continue;
        }
        const char c = s[++i];
        out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
    }
    return out;
}
// Whether the expression that ends before piece i really ends there: Squirrel ends one at the line's end unless an
// operator goes on.
bool ends_before(const Unit &u, std::size_t i)
{
    if (i >= u.pieces.size())
        return true;
    const auto t = u.text(i);
    if (t == ";" || t == "}" || t == ")" || t == "]" || t == ",")
        return true;
    return u.pieces[i].line > u.pieces[i - 1].line && std::string_view("+-*/.?:([=<>&|%").find(t[0]) == std::string_view::npos;
}
std::size_t expression_end(const Unit &u, std::size_t i)
{
    const auto from = i;
    for (; i < u.pieces.size(); ++i)
    {
        if (i > from && ends_before(u, i))
            break;
        const auto t = u.text(i);
        if ((t == "(" || t == "[" || t == "{") && u.match[i] != SIZE_MAX)
            i = u.match[i];
    }
    return std::min(i, u.pieces.size());
}
// Splits [first, last) at commas outside brackets and vectors.
std::vector<std::pair<std::size_t, std::size_t>> split(const Unit &u, std::size_t first, std::size_t last)
{
    std::vector<std::pair<std::size_t, std::size_t>> out;
    auto begin = first;
    for (auto i = first; i < last; ++i)
    {
        const auto t = u.text(i);
        if ((t == "(" || t == "[" || t == "{") && u.match[i] < last)
            i = u.match[i];
        else if (t == "<")
        {
            // A vector starts where a value is expected and a type list follows a type; both hold commas.
            const auto kind = i > first ? u.pieces[i - 1].kind : Piece::Mark;
            const auto before = i > first ? u.text(i - 1) : std::string_view(",");
            const bool value = kind == Piece::Mark && before != ")" && before != "]";
            if (!value && before != "array" && before != "table")
                continue;
            int depth = 0;
            for (auto k = i; k < last; ++k)
            {
                const auto c = u.text(k);
                if ((c == "(" || c == "[" || c == "{") && u.match[k] < last)
                    k = u.match[k];
                else
                    depth += (c == "<") - (c == ">");
                if (!depth)
                {
                    i = k;
                    break;
                }
            }
        }
        else if (t == ",")
        {
            out.push_back({begin, i});
            begin = i + 1;
        }
    }
    if (begin < last)
        out.push_back({begin, last});
    return out;
}

void read_function(Unit &u, std::size_t at, const Profile &p)
{
    Function f;
    f.name = u.text(at + 1);
    f.first = u.pieces[at + 1].first;
    f.last = u.pieces[at + 1].last;
    f.line = u.pieces[at + 1].line;
    const auto open = at + 2, close = u.match[open];
    if (close == SIZE_MAX)
        return;
    bool callback = false;
    for (const auto &[a, b] : split(u, open + 1, close))
    {
        Param q;
        auto end = b;
        for (auto i = a; i < b; ++i)
        {
            if (u.text(i) == "(" && u.match[i] < b)
            {
                i = u.match[i];
                continue;
            }
            if (u.text(i) == "=")
            {
                end = i;
                break;
            }
            q.function |= u.text(i) == "functionref";
        }
        if (end > a && u.name(end - 1))
            q.name = u.text(end - 1);
        q.text = end > a + 1 && u.text(a) == "string";
        callback |= q.function;
        f.params.push_back(std::move(q));
    }
    if (callback)
        for (std::size_t i = 0; i < f.params.size(); ++i)
            if (const auto it = p.handler_parameters.find(lower(f.params[i].name));
                it != p.handler_parameters.end() && f.params[i].text)
                f.contract.add(int(i), {it->second, Does::Handles});
    auto body = close + 1;
    if (u.text(body) == ":" && u.text(body + 1) == "(" && u.match[body + 1] != SIZE_MAX)
        body = u.match[body + 1] + 1;
    if (u.text(body) == "{" && u.match[body] != SIZE_MAX)
    {
        f.body = body;
        f.end = u.match[body];
    }
    // Local variables: what is written once can be followed, anything else is not known.
    for (auto i = f.body; i < f.end; ++i)
    {
        if (!u.name(i))
            continue;
        if (u.text(i) == "foreach" && u.text(i + 1) == "(" && u.match[i + 1] != SIZE_MAX)
        {
            const auto stop = u.match[i + 1];
            for (auto k = i + 2; k < stop; ++k)
                if (u.text(k) == "in" && u.name(k))
                {
                    auto &value = f.locals[std::string(u.text(k - 1))];
                    ++value.writes;
                    value.loop = true;
                    value.first = k + 1;
                    value.last = stop;
                    for (auto j = i + 2; j + 1 < k; ++j)
                        if (u.name(j) && u.text(j + 1) == ",")
                            f.locals[std::string(u.text(j))].writes += 2;
                    break;
                }
            continue;
        }
        if (u.text(i - 1) == "." || i + 1 >= f.end)
            continue;
        const auto next = u.text(i + 1), after = u.text(i + 2);
        const bool adjacent = i + 2 < u.pieces.size() && u.pieces[i + 1].last == u.pieces[i + 2].first;
        const bool compound = next.size() == 1 && std::string_view("+-*/%").find(next[0]) != std::string_view::npos &&
                              after == "=" && adjacent;
        if (compound)
            f.locals[std::string(u.text(i))].writes += 2;
        else if (next == "=" && !(after == "=" && adjacent))
        {
            auto &value = f.locals[std::string(u.text(i))];
            ++value.writes;
            value.first = i + 2;
            value.last = expression_end(u, i + 2);
        }
        else if (u.name(i - 1) && !p.words.contains(std::string(u.text(i - 1))) && !p.words.contains(std::string(u.text(i))) && next != "(")
            f.locals.try_emplace(std::string(u.text(i))); // declared without a value
    }
    u.named.try_emplace(f.name, int(u.functions.size()));
    u.functions.push_back(std::move(f));
}

// side: index into RealmRows::state, or -1 for a script without conditions.
Unit read_unit(const Source &source, const std::vector<Piece> &pieces, const rewire::RealmRows *rows, int side)
{
    const auto &p = profile();
    Unit u;
    u.source = &source;
    if (rows && side >= 0)
    {
        const auto &state = rows->state[std::size_t(side)];
        for (const auto &piece : pieces)
            if (piece.line >= state.size() || state[piece.line] != 0)
                u.pieces.push_back(piece);
    }
    else
        u.pieces = pieces;
    u.match.assign(u.pieces.size(), SIZE_MAX);
    std::vector<std::size_t> open;
    for (std::size_t i = 0; i < u.pieces.size(); ++i)
    {
        if (u.pieces[i].kind != Piece::Mark)
            continue;
        const char c = u.text(i)[0];
        if (c == '(' || c == '[' || c == '{')
            open.push_back(i);
        else if (c == ')' || c == ']' || c == '}')
        {
            const char wanted = c == ')' ? '(' : c == ']' ? '[' : '{';
            auto at = open.size();
            while (at && u.text(open[at - 1])[0] != wanted)
                --at;
            if (!at)
                continue;
            u.match[i] = open[at - 1];
            u.match[open[at - 1]] = i;
            open.resize(at - 1);
        }
    }
    std::unordered_set<std::string> global;
    bool all_global = false;
    for (std::size_t i = 0; i < u.pieces.size(); ++i)
    {
        const auto t = u.text(i);
        if (t == "{" && u.match[i] != SIZE_MAX)
        {
            i = u.match[i];
            continue;
        }
        if (!u.name(i))
            continue;
        all_global |= t == "globalize_all_functions";
        if (t == "function" && u.name(i + 1))
        {
            if (i && u.text(i - 1) == "global")
                global.emplace(u.text(i + 1));
            else if (u.text(i + 2) == "(")
            {
                read_function(u, i, p);
                if (!u.functions.empty() && u.functions.back().end > i)
                    i = u.functions.back().end;
            }
            continue;
        }
        u.top_names.emplace(t);
        if (t != "const")
            continue;
        const bool everywhere = i && u.text(i - 1) == "global";
        const auto name = u.name(i + 2) ? i + 2 : i + 1;
        if (u.name(name) && u.text(name + 1) == "=" && name + 2 < u.pieces.size() &&
            u.pieces[name + 2].kind == Piece::String && ends_before(u, name + 3))
        {
            const std::string key(u.text(name));
            u.constants[key] = unquote(u.text(name + 2));
            if (everywhere)
                u.global_constants[key] = u.constants[key];
        }
    }
    for (auto &f : u.functions)
        f.global = all_global || global.contains(f.name);
    for (std::size_t n = 0; n < u.functions.size(); ++n)
        for (auto i = u.functions[n].body; i < u.functions[n].end; ++i)
        {
            if (!u.name(i) || u.text(i + 1) != "(" || u.match[i + 1] == SIZE_MAX || p.words.contains(std::string(u.text(i))) ||
                u.text(i - 1) == "function")
                continue;
            Call c;
            c.name = i;
            c.open = i + 1;
            c.member = u.text(i - 1) == ".";
            c.function = int(n);
            for (const auto &[a, b] : split(u, i + 2, u.match[i + 1]))
                c.args.push_back({a, b, {}});
            u.call_at[i] = u.calls.size();
            u.calls.push_back(std::move(c));
        }
    return u;
}

struct Lookup // constants of all scripts
{
    const Names *project = nullptr, *game = nullptr;
    const std::string *constant(const Unit &u, const std::string &name) const
    {
        if (const auto it = u.constants.find(name); it != u.constants.end())
            return &it->second;
        for (const auto *from : {project, game})
            if (from)
                if (const auto it = from->find(name); it != from->end())
                    return &it->second;
        return nullptr;
    }
};
Value evaluate(const Unit &u, const Function &f, std::size_t first, std::size_t last, const Lookup &constants,
               std::set<std::string> &visited)
{
    while (last > first + 1 && u.text(first) == "(" && u.match[first] == last - 1)
        ++first, --last;
    if (last == first + 1)
    {
        if (u.pieces[first].kind == Piece::String)
            return {{unquote(u.text(first))}, -1};
        if (!u.name(first))
            return {};
        const std::string name(u.text(first));
        const auto local = f.locals.find(name);
        if (const int param = f.param(name); param >= 0)
            return {{}, local == f.locals.end() ? param : -1};
        if (local != f.locals.end())
        {
            if (local->second.writes != 1 || local->second.last <= local->second.first || !visited.insert(name).second)
                return {};
            const auto &l = local->second;
            Value out;
            if (!l.loop)
                out = evaluate(u, f, l.first, l.last, constants, visited);
            else if (u.text(l.first) == "[" && u.match[l.first] == l.last - 1) // a list written in place
                for (const auto &[a, b] : split(u, l.first + 1, l.last - 1))
                {
                    auto one = evaluate(u, f, a, b, constants, visited);
                    if (one.texts.empty())
                    {
                        out = {};
                        break;
                    }
                    out.texts.insert(out.texts.end(), one.texts.begin(), one.texts.end());
                }
            visited.erase(name);
            return out;
        }
        if (const auto *text = constants.constant(u, name))
            return {{*text}, -1};
        return {};
    }
    // a ? b : c is either text, and a + b joins them.
    std::size_t question = 0, colon = 0;
    std::vector<std::size_t> joins;
    for (auto i = first; i < last; ++i)
    {
        const auto t = u.text(i);
        if ((t == "(" || t == "[" || t == "{") && u.match[i] < last)
            i = u.match[i];
        else if (t == "?" && !question)
            question = i;
        else if (t == ":" && question && !colon)
            colon = i;
        else if (t == "+")
            joins.push_back(i);
    }
    if (question && colon)
    {
        auto a = evaluate(u, f, question + 1, colon, constants, visited),
             b = evaluate(u, f, colon + 1, last, constants, visited);
        if (a.texts.empty() || b.texts.empty())
            return {};
        a.texts.insert(a.texts.end(), b.texts.begin(), b.texts.end());
        return a;
    }
    if (joins.empty())
        return {};
    joins.push_back(last);
    std::vector<std::string> texts{""};
    auto from = first;
    for (const auto to : joins)
    {
        if (to <= from)
            return {};
        const auto part = evaluate(u, f, from, to, constants, visited);
        if (part.texts.empty())
            return {};
        std::vector<std::string> next;
        for (const auto &a : texts)
            for (const auto &b : part.texts)
                next.push_back(a + b);
        texts = std::move(next);
        from = to + 1;
    }
    return {texts, -1};
}
Value evaluate(const Unit &u, int function, std::size_t first, std::size_t last, const Lookup &constants)
{
    std::set<std::string> visited;
    return evaluate(u, u.functions[std::size_t(function)], first, last, constants, visited);
}

struct Definition
{
    Place place;
    Contract contract;
    std::vector<Param> params;
    std::size_t file = 0; // of the game index
};
struct Reference
{
    Use use{};
    std::string name, via;
    Place place;
    std::string expression; // runtime only: what the script writes
    std::string parameter_of;
    std::vector<std::string> on; // input, output: names of the entities it is for, as "<role number>name"
    bool runtime = false;
    std::size_t file = 0;
};
using Registry = std::map<std::pair<Role, std::string>, std::vector<std::size_t>>;
}

struct Game
{
    struct File
    {
        std::string path; // lower case, below vscripts
        fs::path file;
        std::string condition;
        bool every_map = false;
        std::set<std::string> maps;
        bool loads(std::string_view map) const { return every_map || maps.contains(std::string(map)); }
    };
    std::vector<File> files;
    Names constants;
    std::unordered_map<std::string, std::vector<Definition>> functions; // global ones
    std::vector<Reference> references;
    Registry by_name;
    script_api::Catalog natives;
    // Called by the game's scripts and defined by none of them: they compile, so the engine has these.
    std::set<std::string, std::less<>> engine;
    GameStats stats;

    const Definition *function(const std::string &name, std::string_view map) const
    {
        if (const auto it = functions.find(name); it != functions.end())
            for (const auto &d : it->second)
                if (map.empty() || files[d.file].loads(map))
                    return &d;
        return nullptr;
    }
    bool native(const std::string &name) const
    {
        if (engine.contains(name))
            return true;
        for (const auto i : natives.named(name))
            if (natives.entries[i].name == name && natives.entries[i].kind != "method" && !natives.entries[i].absent)
                return true;
        return false;
    }
};

namespace
{
struct Scope // everything a call can reach besides its own script
{
    std::unordered_map<std::string, std::pair<Unit *, int>> project; // global functions
    const Game *game = nullptr;
    std::string_view map;
};
const Contract *contract_of(const Unit &u, const std::string &name, bool member, const Scope &scope)
{
    const auto &known = profile().functions;
    const auto listed = known.find(name);
    if (member)
        return listed == known.end() ? nullptr : &listed->second;
    if (const auto it = u.named.find(name); it != u.named.end())
    {
        const auto &f = u.functions[std::size_t(it->second)];
        return listed != known.end() && f.global ? &listed->second : &f.contract;
    }
    if (listed != known.end())
        return &listed->second;
    if (const auto it = scope.project.find(name); it != scope.project.end())
        return &it->second.first->functions[std::size_t(it->second.second)].contract;
    if (scope.game)
        if (const auto *d = scope.game->function(name, scope.map))
            return &d->contract;
    return nullptr;
}
// A function that hands its parameter to a known one asks for the same kind of name. Repeats until nothing is new.
void pass_on(std::vector<Unit> &units, const Scope &scope)
{
    struct Step
    {
        Unit *unit;
        const Call *call;
        int arg, param;
        std::string name;
    };
    std::vector<Step> steps;
    for (auto &u : units)
        for (const auto &c : u.calls)
            for (std::size_t i = 0; i < c.args.size(); ++i)
                if (c.args[i].value.param >= 0)
                    steps.push_back({&u, &c, int(i), c.args[i].value.param, std::string(u.text(c.name))});
    for (bool more = true; more;)
    {
        more = false;
        for (const auto &s : steps)
            if (const auto *contract = contract_of(*s.unit, s.name, s.call->member, scope))
                if (const auto *uses = contract->uses(s.call->member, s.arg))
                {
                    const auto copy = *uses; // the function may call itself
                    for (const auto &use : copy)
                        more |= s.unit->functions[std::size_t(s.call->function)].contract.add(s.param, use);
                }
    }
}
void evaluate_calls(Unit &u, const Lookup &constants)
{
    for (auto &c : u.calls)
        for (auto &a : c.args)
            a.value = evaluate(u, c.function, a.first, a.last, constants);
}
std::string expression_text(const Unit &u, std::size_t first, std::size_t last)
{
    std::string out;
    bool space = false;
    for (const char c : std::string_view(u.source->text)
                            .substr(u.pieces[first].first, u.pieces[last - 1].last - u.pieces[first].first))
    {
        const bool blank = c == ' ' || c == '\t' || c == '\r' || c == '\n';
        if (!blank && space && !out.empty())
            out += ' ';
        if (!blank)
            out += c;
        space = blank;
    }
    return out;
}
// The names of the entities an expression stands for, as far as the script says: a find call, a list it runs over,
// or the entity a handler was registered for.
using Handled = std::unordered_map<std::string, std::vector<std::string>>;
std::vector<std::string> entity_names(const Unit &u, int function, std::size_t last, const Scope &scope,
                                      const Handled &handled, std::set<std::string> &visited)
{
    auto i = last; // piece that ends the expression
    while (u.text(i) == "]" && u.match[i] != SIZE_MAX && u.match[i])
        i = u.match[i] - 1;
    if (u.text(i) == ")" && u.match[i] != SIZE_MAX && u.match[i])
    {
        const auto found = u.call_at.find(u.match[i] - 1);
        if (found == u.call_at.end())
            return {};
        const auto &c = u.calls[found->second];
        const auto *contract = contract_of(u, std::string(u.text(c.name)), c.member, scope);
        std::vector<std::string> out;
        if (contract)
            for (std::size_t a = 0; a < c.args.size(); ++a)
                if (const auto *uses = contract->uses(c.member, int(a)))
                    for (const auto &use : *uses)
                        if (names_entities(use.role) && (use.does == Does::Finds || use.does == Does::Creates))
                            for (const auto &text : c.args[a].value.texts)
                                out.push_back(char('0' + int(use.role)) + text);
        return out;
    }
    if (!u.name(i) || (i && u.text(i - 1) == "."))
        return {};
    const std::string name(u.text(i));
    const auto &f = u.functions[std::size_t(function)];
    if (const auto it = f.locals.find(name); it != f.locals.end())
    {
        if (it->second.writes != 1 || it->second.last <= it->second.first || !visited.insert(name).second)
            return {};
        return entity_names(u, function, it->second.last - 1, scope, handled, visited);
    }
    if (f.param(name) == 0)
        if (const auto it = handled.find(u.source->name + "\n" + f.name); it != handled.end())
            return it->second;
    return {};
}
// Every name a script hands to the game or to another function.
void collect(const Unit &u, const Scope &scope, std::vector<Reference> &out)
{
    Handled handled;
    for (const auto &c : u.calls)
        if (const auto *contract = contract_of(u, std::string(u.text(c.name)), c.member, scope))
        {
            std::vector<std::string> names;
            for (std::size_t a = 0; a < c.args.size(); ++a)
                if (const auto *uses = contract->uses(c.member, int(a)))
                    for (const auto &use : *uses)
                        if (names_entities(use.role) && use.does == Does::Handles)
                            for (const auto &text : c.args[a].value.texts)
                                names.push_back(char('0' + int(use.role)) + text);
            if (!names.empty())
                for (const auto &a : c.args)
                    if (a.last == a.first + 1 && u.name(a.first) && u.named.contains(std::string(u.text(a.first))))
                    {
                        auto &list = handled[u.source->name + "\n" + std::string(u.text(a.first))];
                        list.insert(list.end(), names.begin(), names.end());
                    }
        }
    for (const auto &c : u.calls)
    {
        const std::string via(u.text(c.name));
        const auto *contract = contract_of(u, via, c.member, scope);
        if (!contract)
            continue;
        for (std::size_t a = 0; a < c.args.size(); ++a)
        {
            const auto *uses = contract->uses(c.member, int(a));
            if (!uses || c.args[a].last <= c.args[a].first)
                continue;
            const auto &arg = c.args[a];
            if (arg.last == arg.first + 1 && u.text(arg.first) == "null")
                continue;
            for (const auto &use : *uses)
            {
                Reference r;
                r.use = use;
                r.via = via;
                r.place = u.place(arg.first);
                if (use.role == Role::Input || use.role == Role::Output)
                {
                    std::set<std::string> visited;
                    if (c.member && c.name >= 2)
                        r.on = entity_names(u, c.function, c.name - 2, scope, handled, visited);
                    else if (!c.member && a > 0)
                    {
                        const auto &target = c.args[a - 1]; // the entity or its targetname comes before the input
                        if (const auto *t = contract->uses(false, int(a - 1)))
                            for (const auto &text : target.value.texts)
                                r.on.push_back(char('0' + int(t->front().role)) + text);
                        else if (target.last > target.first)
                            r.on = entity_names(u, c.function, target.last - 1, scope, handled, visited);
                    }
                }
                for (const auto &text : arg.value.texts)
                    if (!text.empty()) // an empty name asks for nothing
                    {
                        r.name = use.role == Role::Command ? text.substr(0, text.find(' ')) : text;
                        out.push_back(r);
                    }
                if (!arg.value.texts.empty())
                    continue;
                r.runtime = true;
                r.expression = expression_text(u, arg.first, arg.last);
                if (arg.value.param >= 0)
                    r.parameter_of = u.functions[std::size_t(c.function)].name;
                out.push_back(std::move(r));
            }
        }
    }
    // entity.kv.key = value, and comparisons with the methods that return a name.
    for (std::size_t n = 0; n < u.functions.size(); ++n)
        for (auto i = u.functions[n].body; i + 3 < u.functions[n].end; ++i)
        {
            if (!u.name(i) || u.text(i - 1) != ".")
                continue;
            Reference r;
            std::size_t first = 0, last = 0;
            if (u.text(i) == "kv" && u.text(i + 1) == "." && u.text(i + 3) == "=" && u.text(i + 4) != "=")
            {
                const auto key = u.text(i + 2);
                const auto role = std::ranges::find(kRoleKeys, key);
                if (role == std::end(kRoleKeys) || !names_entities(Role(role - kRoleKeys)))
                    continue;
                r.use = {Role(role - kRoleKeys), Does::Gives};
                r.via = "kv." + std::string(key);
                first = i + 4;
                last = expression_end(u, first);
            }
            else if (const auto it = profile().name_methods.find(std::string(u.text(i)));
                     it != profile().name_methods.end() && u.text(i + 1) == "(" && u.match[i + 1] == i + 2 &&
                     (u.text(i + 3) == "=" || u.text(i + 3) == "!") && u.text(i + 4) == "=")
            {
                r.use = {it->second, Does::Compares};
                r.via = it->first;
                first = i + 5;
                last = first + 1;
            }
            if (last <= first || last > u.pieces.size())
                continue;
            const auto value = evaluate(u, int(n), first, last, {nullptr, nullptr});
            auto texts = value.texts;
            if (texts.empty() && u.name(first) && last == first + 1)
            {
                Lookup constants;
                Names project;
                constants.game = scope.game ? &scope.game->constants : nullptr;
                if (const auto *text = constants.constant(u, std::string(u.text(first))))
                    texts.push_back(*text);
            }
            r.place = u.place(first);
            if (texts.empty() && r.use.does == Does::Gives)
            {
                r.runtime = true;
                r.expression = expression_text(u, first, last);
                out.push_back(r);
            }
            for (const auto &text : texts)
                if (!text.empty())
                {
                    r.name = text;
                    out.push_back(r);
                }
        }
}
std::string read_file(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
unsigned sides_of(std::string_view realm)
{
    unsigned out = 0;
    const char *names[] = {"SERVER", "CLIENT", "UI"};
    for (int i = 0; i < 3; ++i)
        if (rewire::realm_condition(std::string(realm), names[i]) != 0)
            out |= 1u << i;
    return out;
}
// The units of a script: one per VM that loads it when it has conditions, else a single one.
void add_units(const Source &source, unsigned sides, std::vector<Unit> &out)
{
    const auto pieces = script_api::pieces(source.text);
    if (source.text.find("#if") == std::string::npos)
    {
        out.push_back(read_unit(source, pieces, nullptr, -1));
        return;
    }
    const auto rows = rewire::realm_rows(source.text);
    for (int side = 0; side < 3; ++side)
        if (sides & (1u << side))
            out.push_back(read_unit(source, pieces, &rows, side));
}
bool declared(const Unit &u, int function, const std::string &name)
{
    const auto &f = u.functions[std::size_t(function)];
    return f.param(name) >= 0 || f.locals.contains(name) || u.top_names.contains(name);
}
} // namespace

std::shared_ptr<const Game> game_index(const fs::path &folder)
{
    static std::mutex lock;
    static std::map<fs::path, std::shared_ptr<const Game>> cache;
    std::lock_guard guard(lock);
    if (const auto it = cache.find(folder); it != cache.end())
        return it->second;
    const auto root = folder / "platform" / "scripts", vscripts = root / "vscripts";
    std::error_code ec;
    if (folder.empty() || !fs::is_directory(vscripts, ec))
        return cache[folder] = nullptr;
    auto game = std::make_shared<Game>();
    std::map<std::string, Game::File> files;
    const auto list = [&](const fs::path &path, const std::string &map) {
        for (auto &row : script_api::script_conditions(read_file(path)))
        {
            auto &f = files[row.script];
            f.path = row.script;
            f.condition = row.condition;
            if (map.empty())
                f.every_map = true;
            else
                f.maps.insert(map);
        }
    };
    list(vscripts / "scripts.rson", {});
    for (auto it = fs::directory_iterator(root / "levels", ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        if (lower(it->path().extension().string()) == ".rson")
            list(it->path(), lower(it->path().stem().string()));
    for (auto &[path, f] : files)
        if (f.file = vscripts / fs::u8path(path); fs::is_regular_file(f.file, ec))
            game->files.push_back(std::move(f));

    std::vector<Source> sources(game->files.size());
    std::vector<std::vector<Unit>> parts(sources.size());
    map_parallel_for_ordered(sources.size(), {}, [&](std::size_t i) {
        const auto &f = game->files[i];
        sources[i] = {f.path, f.condition, read_file(f.file), -1, f.file};
        add_units(sources[i], sides_of(f.condition), parts[i]);
    });
    std::vector<Unit> units;
    std::vector<std::size_t> file_of;
    for (std::size_t i = 0; i < parts.size(); ++i)
        for (auto &u : parts[i])
        {
            game->constants.insert(u.global_constants.begin(), u.global_constants.end());
            units.push_back(std::move(u));
            file_of.push_back(i);
        }
    map_parallel_for_ordered(units.size(), {},
                             [&](std::size_t i) { evaluate_calls(units[i], {nullptr, &game->constants}); });
    Scope scope;
    for (auto &u : units)
        for (std::size_t f = 0; f < u.functions.size(); ++f)
            if (u.functions[f].global)
                scope.project.try_emplace(u.functions[f].name, std::pair{&u, int(f)});
    pass_on(units, scope);
    std::vector<std::vector<Reference>> found(units.size());
    map_parallel_for_ordered(units.size(), {}, [&](std::size_t i) { collect(units[i], scope, found[i]); });
    std::set<std::tuple<std::size_t, std::size_t, Role, Does, std::string>> seen;
    for (std::size_t i = 0; i < units.size(); ++i)
    {
        for (auto &r : found[i])
        {
            if (!seen.insert({file_of[i], r.place.first, r.use.role, r.use.does, r.name}).second)
                continue;
            r.file = file_of[i];
            if (r.runtime)
            {
                ++game->stats.runtime;
                continue; // nothing to compare a map with
            }
            game->by_name[{r.use.role, r.name}].push_back(game->references.size());
            game->references.push_back(std::move(r));
        }
        for (const auto &f : units[i].functions)
        {
            if (!f.global)
                continue;
            auto &all = game->functions[f.name];
            if (std::ranges::any_of(all, [&](const Definition &d) { return d.file == file_of[i]; }))
                continue;
            Definition d;
            d.place = {-1, units[i].source->file, units[i].source->name, f.first, f.last, int(f.line) + 1};
            d.contract = f.contract;
            d.params = f.params;
            d.file = file_of[i];
            all.push_back(std::move(d));
        }
    }
    game->natives = script_api::build({}, folder);
    std::map<std::string, std::size_t> unknown;
    for (const auto &u : units)
        for (const auto &c : u.calls)
        {
            const std::string name(u.text(c.name));
            if (c.member)
                continue;
            ++game->stats.calls;
            if (!u.named.contains(name) && !declared(u, c.function, name) && !game->functions.contains(name) &&
                !game->native(name))
            {
                ++unknown[name];
                ++game->stats.unknown_calls;
            }
        }
    std::vector<std::pair<std::size_t, std::string>> order;
    for (const auto &[name, n] : unknown)
    {
        order.push_back({n, name});
        game->engine.insert(name);
    }
    std::ranges::sort(order, std::greater{});
    for (auto &[n, name] : order)
        game->stats.unknown.push_back(name + " " + std::to_string(n));
    game->stats.files = game->files.size();
    game->stats.functions = game->functions.size();
    game->stats.names = game->references.size();
    return cache[folder] = game;
}
GameStats game_stats(const Game &game)
{
    return game.stats;
}

const char *section_title(Section section)
{
    constexpr const char *titles[] = {"Attached to", "Entities",          "Inputs and outputs", "Callbacks",
                                      "Signals",     "Network and remote", "Offers",             "Calls"};
    static_assert(std::size(titles) == std::size_t(Section::Count));
    return titles[std::size_t(section)];
}

namespace
{
// Entities of the map by the names scripts use.
struct EntityNames
{
    struct Name
    {
        std::string text;
        std::vector<ObjectId> entities;
    };
    std::array<std::map<std::string, std::vector<Name>>, 4> by_role; // lower case, then each spelling
    std::unordered_map<ObjectId, std::string> classes;
    std::unordered_set<std::string> flags;

    struct Match
    {
        std::vector<ObjectId> entities;
        std::string spelling; // set when only the case differs
    };
    Match find(Role role, const std::string &name, bool wildcard) const
    {
        Match out;
        const auto &all = by_role[std::size_t(role)];
        const auto key = lower(name);
        if (wildcard && key.ends_with('*'))
        {
            const auto prefix = key.substr(0, key.size() - 1);
            for (auto it = all.lower_bound(prefix); it != all.end() && it->first.starts_with(prefix); ++it)
                for (const auto &n : it->second)
                    out.entities.insert(out.entities.end(), n.entities.begin(), n.entities.end());
            return out;
        }
        const auto it = all.find(key);
        if (it == all.end())
            return out;
        for (const auto &n : it->second)
            if (n.text == name)
                return {n.entities, {}};
        for (const auto &n : it->second)
            out.entities.insert(out.entities.end(), n.entities.begin(), n.entities.end());
        out.spelling = it->second.front().text;
        return out;
    }
};
std::string plural(std::size_t n, const char *one, const char *many)
{
    return std::to_string(n) + " " + (n == 1 ? one : many);
}
std::string where(const Place &p)
{
    return p.script + " line " + std::to_string(p.line);
}

class Builder
{
  public:
    Builder(const Document &document, std::string_view map, const Game *game)
        : document_(document), map_(lower(map)), game_(game)
    {
        report_.game_scripts = game != nullptr;
    }
    Report run()
    {
        read_entities();
        read_scripts();
        for (std::size_t i = 0; i < sources_.size(); ++i)
        {
            Script s;
            s.name = sources_[i].name;
            s.realm = sources_[i].realm;
            s.document = sources_[i].document;
            s.file = sources_[i].file;
            report_.scripts.push_back(std::move(s));
        }
        attachments();
        for (const auto &r : references_)
            add(script_of(r.place), resolve(r), r.place);
        functions();
        entity_connections();
        game_references();
        for (auto &s : report_.scripts)
        {
            std::ranges::stable_sort(s.links, {}, &Link::section);
            s.problems = std::size_t(
                std::ranges::count_if(s.links, [](const Link &l) { return l.state == State::Problem; }));
        }
        report_.map_problems = std::size_t(
            std::ranges::count_if(report_.map, [](const Link &l) { return l.state == State::Problem; }));
        return std::move(report_);
    }

  private:
    void read_entities()
    {
        std::map<std::string, SheetRow> sheets[3];
        std::map<std::string, std::map<std::string, std::size_t>> kinds[3];
        for (const auto &e : document_.entities)
        {
            const std::string *classname = nullptr;
            for (const auto &[key, value] : e.properties)
                if (key == "classname" && !classname)
                    classname = &value;
            if (classname)
                names_.classes[e.id] = *classname;
            for (const auto &[key, value] : e.properties)
            {
                if (value.empty())
                    continue;
                for (int role = 0; role < 4; ++role)
                    if (key == kRoleKeys[role])
                    {
                        auto &spellings = names_.by_role[std::size_t(role)][lower(value)];
                        auto it = std::ranges::find(spellings, value, &EntityNames::Name::text);
                        if (it == spellings.end())
                            it = spellings.insert(spellings.end(), {value, {}});
                        it->entities.push_back(e.id);
                        if (Role(role) == Role::EditorClass)
                            continue;
                        const int sheet = Role(role) == Role::Classname ? 0 : Role(role) == Role::TargetName ? 1 : 2;
                        sheets[sheet][value].entities.push_back(e.id);
                        ++kinds[sheet][value][classname ? *classname : std::string()];
                    }
                if (key.find(profile().flag_key) != std::string::npos)
                    for (std::size_t at = 0; at < value.size();) // a key can list several flags
                    {
                        const auto end = std::min(value.find(' ', at), value.size());
                        names_.flags.insert(value.substr(at, end - at));
                        at = end + 1;
                    }
            }
        }
        std::vector<SheetRow> *lists[] = {&report_.classnames, &report_.targetnames, &report_.script_names};
        for (int i = 0; i < 3; ++i)
            for (auto &[name, row] : sheets[i])
            {
                row.name = name;
                if (i == 0)
                    row.detail = rb_entity_description_s3(name);
                else
                    for (const auto &[kind, n] : kinds[i][name])
                        row.detail += (row.detail.empty() ? "" : ", ") + (kind.empty() ? "no classname" : kind);
                lists[i]->push_back(std::move(row));
            }
        for (const auto &c : rb_entity_schema_s3())
        {
            if (!report_.game_classes.empty() && report_.game_classes.back().name == c.classname)
                continue;
            SheetRow row;
            row.name = c.classname;
            row.detail = rb_entity_description_s3(c.classname);
            row.entities = names_.find(Role::Classname, row.name, false).entities;
            report_.game_classes.push_back(std::move(row));
        }
    }
    void read_scripts()
    {
        std::set<std::string> own;
        for (std::size_t i = 0; i < document_.scripts.size(); ++i)
        {
            const auto &s = document_.scripts[i];
            sources_.push_back({map_scripts::display_name(s), s.realm, s.text, int(i), {}});
            own.insert(lower(map_scripts::compiled_path(s, map_)));
        }
        if (game_)
            for (std::size_t i = 0; i < game_->files.size(); ++i)
            {
                const auto &f = game_->files[i];
                if (f.every_map || !f.maps.contains(map_) || own.contains(f.path) || own.contains("scripts/vscripts/" + f.path))
                    continue;
                sources_.push_back({f.path, f.condition, read_file(f.file), -1, f.file});
                shown_files_.insert(i);
            }
        std::vector<std::vector<Unit>> parts(sources_.size());
        map_parallel_for_ordered(sources_.size(), {},
                                 [&](std::size_t i) { add_units(sources_[i], sides_of(sources_[i].realm), parts[i]); });
        for (auto &part : parts)
            for (auto &u : part)
            {
                constants_.insert(u.global_constants.begin(), u.global_constants.end());
                units_.push_back(std::move(u));
            }
        for (auto &u : units_)
            evaluate_calls(u, {&constants_, game_ ? &game_->constants : nullptr});
        scope_.game = game_;
        scope_.map = map_;
        for (auto &u : units_)
            for (std::size_t f = 0; f < u.functions.size(); ++f)
            {
                if (u.functions[f].global)
                    scope_.project.try_emplace(u.functions[f].name, std::pair{&u, int(f)});
                else
                    private_.try_emplace(u.functions[f].name, std::pair{&u, int(f)});
            }
        pass_on(units_, scope_);
        std::set<std::tuple<std::string, std::size_t, Role, Does, std::string>> seen;
        for (const auto &u : units_)
        {
            std::vector<Reference> found;
            collect(u, scope_, found);
            for (auto &r : found)
                if (seen.insert({r.place.script, r.place.first, r.use.role, r.use.does, r.name}).second)
                {
                    if (!r.runtime)
                        by_name_[{r.use.role, r.name}].push_back(references_.size());
                    references_.push_back(std::move(r));
                }
        }
    }
    int script_of(const Place &p) const
    {
        for (std::size_t i = 0; i < sources_.size(); ++i)
            if (sources_[i].document == p.document && sources_[i].name == p.script)
                return int(i);
        return -1;
    }
    void add(int script, Link link, const Place &at)
    {
        if (script < 0)
            return;
        auto &links = report_.scripts[std::size_t(script)].links;
        const auto key = std::tie(link.name, link.action, link.via, link.note);
        auto [it, fresh] =
            index_.try_emplace({script, link.section, link.name, link.action + "\n" + link.via + "\n" + link.note}, links.size());
        (void)key;
        if (fresh)
            links.push_back(std::move(link));
        auto &places = links[it->second].at;
        if (at.line && std::ranges::find(places, at) == places.end())
            places.push_back(at);
    }
    // The first reference of the project, else of the game's scripts on this map, that satisfies the condition.
    template <class F> std::vector<Place> other_ends(Role role, const std::string &name, F wanted, bool game) const
    {
        std::vector<Place> out;
        if (const auto it = by_name_.find({role, name}); it != by_name_.end())
            for (const auto i : it->second)
                if (wanted(references_[i].use))
                    out.push_back(references_[i].place);
        if (game && game_)
            if (const auto it = game_->by_name.find({role, name}); it != game_->by_name.end())
                for (const auto i : it->second)
                {
                    const auto &r = game_->references[i];
                    if (game_->files[r.file].loads(map_) && !shown_files_.contains(r.file) && wanted(r.use))
                        out.push_back(r.place);
                }
        return out;
    }
    const Function *project_function(const Unit *u, const std::string &name, const Unit **in) const
    {
        if (u)
            for (const auto &other : units_) // another VM's view of the same script counts as the same script
                if (other.source == u->source)
                    if (const auto it = other.named.find(name); it != other.named.end())
                    {
                        *in = &other;
                        return &other.functions[std::size_t(it->second)];
                    }
        if (const auto it = scope_.project.find(name); it != scope_.project.end())
        {
            *in = it->second.first;
            return &it->second.first->functions[std::size_t(it->second.second)];
        }
        return nullptr;
    }
    static Place place_of(const Unit &u, const Function &f)
    {
        return {u.source->document, u.source->file, u.source->name, f.first, f.last, int(f.line) + 1};
    }

    Link resolve(const Reference &r) const
    {
        Link l;
        l.section = section_of(r.use.role);
        l.name = r.name;
        l.action = action_text(r.use.role, r.use.does);
        l.via = r.via;
        if (r.runtime)
        {
            l.name = r.expression;
            l.state = State::Runtime;
            l.note = r.parameter_of.empty() ? "The name is known only while the script runs."
                                            : "The name comes from whoever calls " + r.parameter_of + ".";
            return l;
        }
        if (names_entities(r.use.role))
            resolve_entities(r, l);
        else if (r.use.role == Role::Input || r.use.role == Role::Output)
            resolve_port(r, l);
        else
            resolve_name(r, l);
        return l;
    }
    void resolve_entities(const Reference &r, Link &l) const
    {
        const auto role = r.use.role;
        const std::string what = kRoleWords[std::size_t(role)];
        auto match = names_.find(role, r.name, r.use.wildcard);
        l.entities = std::move(match.entities);
        if (role == Role::Classname && !r.use.wildcard && !rb_entity_schema_s3().empty() && !rb_find_entity_s3(r.name) &&
            l.entities.empty())
        {
            l.state = State::Note;
            l.note = "The game's class list has no " + r.name + ".";
            return;
        }
        if (r.use.does == Does::Creates || r.use.does == Does::Gives)
            return;
        if (!match.spelling.empty())
        {
            l.state = State::Note;
            l.note = "The map spells it " + match.spelling + ".";
        }
        if (r.use.one && l.entities.size() > 1)
        {
            l.state = State::Problem;
            l.note = r.via + " needs exactly 1 entity, " + std::to_string(l.entities.size()) + " have this " + what + ".";
        }
        if (!l.entities.empty())
            return;
        l.others = other_ends(role, r.name, [](const Use &u) { return u.does == Does::Gives; }, true);
        if (role == Role::Classname)
        {
            l.state = State::Note;
            l.note = "None is placed in the map. Scripts may create it.";
        }
        else if (!l.others.empty())
        {
            l.state = State::Note;
            l.note = "No placed entity has this " + what + ". " + where(l.others.front()) + " sets it.";
        }
        else if (r.use.does == Does::Removes)
        {
            l.state = State::Note;
            l.note = "No entity in the map has this " + what + ".";
        }
        else
        {
            l.state = State::Problem;
            l.note = "No entity in the map has this " + what + ".";
        }
    }
    // Whether the class lists the input or output; true when the class is not known.
    static bool has_port(const std::string &classname, const std::string &name, bool input)
    {
        const auto *c = rb_find_entity_s3(classname);
        if (!c)
            return true;
        const auto key = lower(name);
        return std::ranges::any_of(c->fields, [&](const S3EntityField &f) {
            return (input ? f.is_input() : f.is_output()) && lower(f.name) == key;
        });
    }
    std::string port_note(const std::vector<ObjectId> &entities, const std::string &name, bool input) const
    {
        for (const auto id : entities)
            if (const auto it = names_.classes.find(id); it != names_.classes.end() && !has_port(it->second, name, input))
                return "The game's class list has no " + std::string(input ? "input " : "output ") + name + " for " +
                       it->second + ".";
        return {};
    }
    void resolve_port(const Reference &r, Link &l) const
    {
        if (r.on.empty())
        {
            l.state = State::Runtime;
            l.note = "Which entity it is for is known only while the script runs.";
            return;
        }
        std::string names;
        std::set<ObjectId> ids;
        std::set<std::string> listed;
        for (const auto &on : r.on)
        {
            const auto name = on.substr(1);
            if (listed.insert(name).second)
                names += (names.empty() ? "" : ", ") + name;
            for (const auto id : names_.find(Role(on[0] - '0'), name, false).entities)
                ids.insert(id);
        }
        l.entities.assign(ids.begin(), ids.end());
        l.note = "On " + names + ".";
        if (auto port = port_note(l.entities, r.name, r.use.role == Role::Input); !port.empty())
        {
            l.state = State::Note;
            l.note = std::move(port);
        }
        else if (l.entities.empty())
        {
            l.state = State::Note;
            l.note += " None is placed in the map.";
        }
    }
    void resolve_name(const Reference &r, Link &l) const
    {
        const auto role = r.use.role;
        const std::string what = kRoleWords[std::size_t(role)];
        const auto registers = [](const Use &u) { return u.does == Does::Registers; };
        if (r.use.does == Does::Registers)
        {
            l.others = other_ends(role, r.name, [](const Use &u) { return u.does != Does::Registers; }, false);
            if (role != Role::Remote)
                return;
            const Unit *in = nullptr;
            if (const auto *f = project_function(nullptr, r.name, &in))
                l.others.push_back(place_of(*in, *f));
            else if (const auto *d = game_ ? game_->function(r.name, map_) : nullptr)
                l.others.push_back(d->place);
            else if (const auto it = private_.find(r.name); it != private_.end())
            {
                l.others.push_back(place_of(*it->second.first, it->second.first->functions[std::size_t(it->second.second)]));
                l.state = State::Problem;
                l.note = "The function is in " + where(l.others.back()) + " but is not global.";
            }
            else if (!r.use.optional)
                unknown(l, "No script has a function with this name.");
            return;
        }
        l.others = other_ends(role, r.name, registers, true);
        if (!l.others.empty())
        {
            l.note = (role == Role::Command ? "Handled in " : "Registered in ") + where(l.others.front()) + ".";
            return;
        }
        if (role == Role::Flag && names_.flags.contains(r.name))
        {
            l.note = "An entity of the map uses this flag.";
            return;
        }
        if (role == Role::Command)
        {
            l.state = State::Note;
            l.note = "No script handles it. It can be a command of the game itself.";
            return;
        }
        // The engine registers some names itself. The game's own scripts using one shows that it exists.
        if (game_)
            if (const auto it = game_->by_name.find({role, r.name}); it != game_->by_name.end())
            {
                l.others.push_back(game_->references[it->second.front()].place);
                l.note = "Also used by the game in " + where(l.others.front()) + ".";
                return;
            }
        unknown(l, role == Role::Signal ? "No script registers this signal. Only an animation played in the map could."
                                        : "No script registers this " + what + ".");
    }
    void unknown(Link &l, std::string note) const
    {
        l.state = game_ ? State::Problem : State::Note;
        l.note = game_ ? std::move(note)
                       : "Not in the project. The game's scripts were not found, so they could not be checked.";
    }

    void attachments()
    {
        std::unordered_map<std::string, std::size_t> by_name;
        for (std::size_t i = 0; i < document_.scripts.size(); ++i)
            if (!document_.scripts[i].level)
                by_name.emplace(document_.scripts[i].name, i);
        for (const auto &e : document_.entities)
        {
            const auto attached = e.property(map_scripts::script_key);
            if (attached.empty())
                continue;
            const auto found = by_name.find(attached);
            if (found == by_name.end())
            {
                Link l;
                l.section = Section::Attached;
                l.state = State::Problem;
                l.name = attached;
                l.action = "Attached script";
                l.note = "The project has no script with this name.";
                l.entities.push_back(e.id);
                report_.map.push_back(std::move(l));
                continue;
            }
            const auto kind = e.property(map_scripts::bind_key);
            Link l;
            l.section = Section::Attached;
            const auto value = e.property(kind);
            l.name = value.empty() ? e.property("classname") : value;
            const auto role = std::ranges::find(kRoleKeys, kind);
            l.action = "Bound by " + (role == std::end(kRoleKeys) ? kind : std::string(kRoleWords[role - kRoleKeys]));
            const auto key = std::tuple{int(found->second), l.section, l.name, l.action + "\n\n"};
            if (value.empty() && role != std::end(kRoleKeys))
            {
                l.state = State::Problem;
                l.note = "The entity has no " + std::string(kRoleWords[role - kRoleKeys]) + ".";
            }
            auto &links = report_.scripts[found->second].links;
            const auto at = l.state == State::Problem ? index_.end() : index_.find(key);
            if (at != index_.end())
                links[at->second].entities.push_back(e.id);
            else
            {
                l.entities.push_back(e.id);
                if (l.state != State::Problem)
                    index_[key] = links.size();
                links.push_back(std::move(l));
            }
            for (const auto &[callback_key, side] : {std::pair{map_scripts::server_callback_key, "server"},
                                                     std::pair{map_scripts::client_callback_key, "client"}})
            {
                const auto name = e.property(callback_key);
                if (name.empty())
                    continue;
                Link c;
                c.section = Section::Callbacks;
                c.name = name;
                c.action = std::string("Runs for the entity on the ") + side;
                const Unit *in = nullptr;
                const Function *f = nullptr;
                for (const auto &u : units_)
                    if (u.source->document == int(found->second) && !f)
                        f = project_function(&u, name, &in);
                Place at_place;
                if (f)
                    at_place = place_of(*in, *f);
                else
                {
                    c.state = State::Problem;
                    c.note = "The script has no function with this name.";
                }
                const auto before = links.size();
                add(int(found->second), std::move(c), at_place);
                auto &row = links.size() > before
                                ? links.back()
                                : links[index_.at({int(found->second), Section::Callbacks, name,
                                                   std::string("Runs for the entity on the ") + side + "\n\n" +
                                                       (f ? "" : "The script has no function with this name.")})];
                row.entities.push_back(e.id);
            }
        }
    }
    void functions()
    {
        std::map<std::pair<const Source *, std::string>, std::vector<Place>> callers;
        struct Pending
        {
            int script;
            Link link;
            Place at;
        };
        for (const auto &u : units_)
            for (const auto &c : u.calls)
            {
                const int script = script_of(u.place(c.name));
                const std::string callee(u.text(c.name));
                if (!c.member)
                    call(u, c, callee, script, callers);
                callbacks(u, c, callee, script, callers);
            }
        std::set<std::pair<const Source *, std::string>> offered;
        for (const auto &u : units_)
            for (const auto &f : u.functions)
            {
                if (!f.global || !offered.insert({u.source, f.name}).second)
                    continue;
                Link l;
                l.section = Section::Offers;
                l.name = f.name;
                l.action = "Function";
                l.others = callers[{u.source, f.name}];
                if (!l.others.empty())
                {
                    std::set<std::string> scripts;
                    for (const auto &p : l.others)
                        scripts.insert(p.script);
                    l.note = "Used by";
                    for (const auto &s : scripts)
                        l.note += (s == *scripts.begin() ? " " : ", ") + s;
                    l.note += ".";
                }
                const auto at = place_of(u, f);
                add(script_of(at), std::move(l), at);
            }
    }
    using Callers = std::map<std::pair<const Source *, std::string>, std::vector<Place>>;
    static void note_caller(Callers &callers, const Unit &in, const std::string &name, const Place &at)
    {
        auto &list = callers[{in.source, name}];
        if (std::ranges::find(list, at) == list.end())
            list.push_back(at);
    }
    // What a bare name stands for: fills the link; false when the name is a variable or a function of the engine.
    bool function_link(const Unit &u, int function, const std::string &name, const Place &at, Link &l, bool must,
                       Callers &callers) const
    {
        if (declared(u, function, name))
            return false;
        const Unit *in = nullptr;
        if (const auto *f = project_function(&u, name, &in))
        {
            if (in->source != u.source)
            {
                l.others.push_back(place_of(*in, *f));
                l.note = "In " + where(l.others.back()) + ".";
                note_caller(callers, *in, name, at);
            }
            else if (!must) // calls inside a script are not connections
                return false;
            return true;
        }
        if (const auto *d = game_ ? game_->function(name, map_) : nullptr)
        {
            l.others.push_back(d->place);
            l.note = "Game script " + where(d->place) + ".";
            return true;
        }
        if (game_ && game_->native(name))
            return false;
        if (const auto it = private_.find(name); it != private_.end())
        {
            const auto &[owner, index] = it->second;
            l.others.push_back(place_of(*owner, owner->functions[std::size_t(index)]));
            l.state = State::Problem;
            l.note = "The function is in " + where(l.others.back()) + " but is not global.";
            return true;
        }
        if (!game_)
            return false;
        if (const auto it = game_->functions.find(name); it != game_->functions.end())
        {
            l.others.push_back(it->second.front().place);
            l.state = State::Problem;
            l.note = "Only " + where(l.others.back()) + " has it, and the game does not load that script on this map.";
            return true;
        }
        if (!game_->natives.game) // without the table of the game's own functions they look like missing ones
        {
            if (!must)
                return false;
            l.state = State::Note;
            l.note = "No script has a function with this name. The game's function table is not built, so it could be "
                     "one of the game's own.";
        }
        else if (must)
        {
            l.state = State::Problem;
            l.note = "No script has a function with this name.";
        }
        else
        {
            l.state = State::Note;
            l.note = "Not found in the project, the game's scripts or the function list.";
        }
        return true;
    }
    void call(const Unit &u, const Call &c, const std::string &callee, int script, Callers &callers)
    {
        Link l;
        l.section = Section::Calls;
        l.name = callee;
        l.action = "Function";
        const auto at = u.place(c.name);
        if (function_link(u, c.function, callee, at, l, false, callers))
            add(script, std::move(l), at);
    }
    // Functions handed to other functions.
    void callbacks(const Unit &u, const Call &c, const std::string &callee, int script, Callers &callers)
    {
        const std::vector<Param> *params = nullptr;
        const Unit *in = nullptr;
        if (!c.member)
        {
            if (const auto *f = project_function(&u, callee, &in))
                params = &f->params;
            else if (const auto *d = game_ ? game_->function(callee, map_) : nullptr)
                params = &d->params;
        }
        for (std::size_t i = 0; i < c.args.size(); ++i)
        {
            const auto &a = c.args[i];
            if (a.last <= a.first || !u.name(a.first))
                continue;
            const std::string name(u.text(a.first));
            Link l;
            l.section = Section::Callbacks;
            l.via = callee;
            l.action = callee;
            for (const auto &other : c.args) // the name it is registered for
                if (!other.value.texts.empty() && &other != &a)
                {
                    l.action += " " + other.value.texts.front();
                    break;
                }
            const auto at = u.place(a.first);
            if (name == "function" && a.last > a.first + 1)
            {
                l.name = "Function written in place";
                add(script, std::move(l), at);
                continue;
            }
            if (a.last != a.first + 1 || name == "null" || name == "true" || name == "false")
                continue;
            const bool wanted = params && i < params->size() && (*params)[i].function;
            if (!wanted)
            {
                const Unit *owner = nullptr;
                if (declared(u, c.function, name) ||
                    !(project_function(&u, name, &owner) || (game_ && game_->function(name, map_))))
                    continue;
            }
            l.name = name;
            if (function_link(u, c.function, name, at, l, true, callers))
                add(script, std::move(l), at);
        }
    }

    void entity_connections()
    {
        const auto &link = rb_entity_semantics_s3().link;
        std::unordered_map<std::string, std::vector<ObjectId>> guids;
        for (const auto &e : document_.entities)
            for (const auto &[key, value] : e.properties)
                if (key == "link_guid" && !value.empty())
                    guids[lower(value)].push_back(e.id);
        for (const auto &e : document_.entities)
        {
            const auto found = names_.classes.find(e.id);
            const std::string classname = found == names_.classes.end() ? std::string() : found->second;
            for (const auto &[key, value] : e.properties)
            {
                if (value.empty())
                    continue;
                Link l;
                l.section = Section::Entities;
                l.entities.push_back(e.id);
                l.name = classname.empty() ? "Entity" : classname;
                entity_io::Connection io;
                if (!link.prefix.empty() && key.starts_with(link.prefix))
                {
                    l.action = "Links to";
                    if (const auto it = guids.find(lower(value)); it != guids.end())
                    {
                        const auto target = names_.classes.find(it->second.front());
                        l.via = target == names_.classes.end() ? value : target->second;
                        l.entities.insert(l.entities.end(), it->second.begin(), it->second.end());
                    }
                    else
                    {
                        l.via = value;
                        l.state = State::Problem;
                        l.note = "No entity in the map has link_guid " + value + ".";
                    }
                }
                else if (const auto it = profile().entity_keys.find(key); it != profile().entity_keys.end())
                {
                    l.action = key;
                    l.via = value.substr(0, value.find(',')); // parentname can name an attachment after a comma
                    point_at(l, it->second);
                }
                else if (entity_output::event_key(key, classname) && entity_io::decode(key, value, io) &&
                         (!io.target.empty() || !io.input.empty()))
                {
                    l.section = Section::Outputs;
                    l.action = key;
                    l.via = io.target;
                    point_at(l, Role::TargetName);
                    if (l.state == State::Found && l.entities.size() > 1)
                        if (auto note = port_note({l.entities.begin() + 1, l.entities.end()}, io.input, true); !note.empty())
                        {
                            l.state = State::Note;
                            l.note = std::move(note);
                        }
                    l.via += " " + io.input;
                }
                else
                    continue;
                report_.map.push_back(std::move(l));
            }
        }
    }
    void point_at(Link &l, Role role) const
    {
        if (l.via.starts_with('!'))
        {
            l.state = State::Runtime;
            l.note = "The game picks the entity when it happens.";
            return;
        }
        auto match = names_.find(role, l.via, true);
        if (!match.entities.empty())
        {
            l.entities.insert(l.entities.end(), match.entities.begin(), match.entities.end());
            return;
        }
        l.others = other_ends(role, l.via, [](const Use &u) { return u.does == Does::Gives; }, true);
        if (!l.others.empty())
        {
            l.state = State::Note;
            l.note = "No placed entity has this targetname. " + where(l.others.front()) + " sets it.";
        }
        else if (!names_.find(Role::Classname, l.via, false).entities.empty())
        {
            l.state = State::Note;
            l.note = "No entity has this targetname, but it is the classname of some.";
        }
        else
        {
            l.state = State::Problem;
            l.note = "No entity in the map has the targetname " + (l.via.empty() ? "it asks for" : l.via) + ".";
        }
    }
    // Scripts every map loads that name entities of this one.
    void game_references()
    {
        if (!game_)
            return;
        std::map<std::size_t, int> rows;
        for (const auto role : {Role::ScriptName, Role::EditorClass, Role::TargetName})
            for (const auto &[key, spellings] : names_.by_role[std::size_t(role)])
                for (const auto &n : spellings)
                    if (const auto it = game_->by_name.find({role, n.text}); it != game_->by_name.end())
                        for (const auto i : it->second)
                        {
                            const auto &r = game_->references[i];
                            if (!game_->files[r.file].loads(map_) || shown_files_.contains(r.file))
                                continue;
                            const auto [row, fresh] = rows.try_emplace(r.file, int(report_.scripts.size()));
                            if (fresh)
                            {
                                Script s;
                                s.name = game_->files[r.file].path;
                                s.realm = game_->files[r.file].condition;
                                s.file = game_->files[r.file].file;
                                s.references_only = true;
                                report_.scripts.push_back(std::move(s));
                            }
                            add(row->second, resolve(r), r.place);
                        }
        const auto first = std::ranges::find_if(report_.scripts, &Script::references_only);
        std::ranges::sort(first, report_.scripts.end(), {}, &Script::name);
    }

    const Document &document_;
    std::string map_;
    const Game *game_;
    Report report_;
    EntityNames names_;
    std::vector<Source> sources_;
    std::vector<Unit> units_;
    Names constants_;
    Scope scope_;
    std::unordered_map<std::string, std::pair<const Unit *, int>> private_;
    std::vector<Reference> references_;
    Registry by_name_;
    std::set<std::size_t> shown_files_;
    std::map<std::tuple<int, Section, std::string, std::string>, std::size_t> index_;
};
} // namespace

bool changed_since(const Editor &editor, std::uint64_t revision)
{
    const auto &log = editor.view_changes();
    auto at = log.size();
    for (auto state = editor.revision(); state != revision;)
    {
        while (at && log[at - 1].to != state)
            --at;
        if (!at)
            return true;
        const auto &c = log[--at];
        if (!c.entities_only || c.brushes || c.keys.empty())
            return true;
        for (const auto &key : c.keys)
            if (key != "origin" && key != "angles" && key != "scale" && key != "modelscale")
                return true;
        state = c.from;
    }
    return false;
}

Report analyze(const Document &document, std::string_view map, const Game *game)
{
    return Builder(document, map, game).run();
}
}
