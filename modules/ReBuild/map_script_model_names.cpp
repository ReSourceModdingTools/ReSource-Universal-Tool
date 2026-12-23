// Model names compared by game scripts (modules/ReBuild/map_script_model_names.hpp).
#include "modules/ReBuild/map_script_model_names.hpp"
#include "foundation/core.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/map_vpk_source.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace rsr::map
{
namespace
{
constexpr std::size_t none = std::size_t(-1);
struct Token
{
    char kind{}; // 's' string (lower case, forward slashes), 'i' identifier, 'n' number, 'p' punctuation
    std::string text;
    std::size_t line{};
    bool is(std::string_view p) const
    {
        return kind != 's' && text == p;
    }
};
struct Script
{
    std::vector<Token> t;
    std::vector<std::size_t> match; // bracket partner, or none
};
struct Function
{
    std::size_t script{}, begin{}, end{};
    std::vector<std::string> parameters;
};
bool opens(const Token &t)
{
    return t.kind == 'p' && (t.text == "(" || t.text == "[" || t.text == "{");
}
bool closes(const Token &t)
{
    return t.kind == 'p' && (t.text == ")" || t.text == "]" || t.text == "}");
}
std::string model_text(std::string s)
{
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i)
        if (s[i] == '\\')
        {
            if (i + 1 < s.size() && s[i + 1] == '\\')
                ++i;
            out += '/';
        }
        else
            out += char(std::tolower(static_cast<unsigned char>(s[i])));
    return out;
}
Script lex(const std::string &s)
{
    Script out;
    std::size_t line = 0, counted = 0;
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; };
    for (std::size_t i = 0; i < s.size();)
    {
        const char c = s[i];
        line += std::size_t(std::count(s.begin() + std::ptrdiff_t(counted), s.begin() + std::ptrdiff_t(i), '\n'));
        counted = i;
        if (std::isspace(static_cast<unsigned char>(c)))
            ++i;
        else if (s.compare(i, 2, "//") == 0)
            i = std::min(s.find('\n', i), s.size());
        else if (s.compare(i, 2, "/*") == 0)
        {
            const auto end = s.find("*/", i + 2);
            i = end == s.npos ? s.size() : end + 2;
        }
        else if (c == '"' || (c == '$' && i + 1 < s.size() && s[i + 1] == '"'))
        {
            auto j = i + (c == '$' ? 2 : 1);
            const auto first = j;
            while (j < s.size() && s[j] != '"' && s[j] != '\n')
                j += s[j] == '\\' ? 2 : 1;
            j = std::min(j, s.size());
            out.t.push_back({'s', model_text(s.substr(first, j - first)), line});
            i = j + 1;
        }
        else if (word(c))
        {
            auto j = i;
            while (j < s.size() && word(s[j]))
                ++j;
            out.t.push_back({std::isdigit(static_cast<unsigned char>(c)) ? 'n' : 'i', s.substr(i, j - i), line});
            i = j;
        }
        else
        {
            static constexpr std::string_view pairs[] = {"==", "!=", "<=", ">=", "&&", "||", "<-", "+="};
            const auto two = std::string_view(s).substr(i, 2);
            const bool pair = std::find(std::begin(pairs), std::end(pairs), two) != std::end(pairs);
            out.t.push_back({'p', s.substr(i, pair ? 2 : 1), line});
            i += pair ? 2 : 1;
        }
    }
    out.match.assign(out.t.size(), none);
    std::vector<std::size_t> stack;
    for (std::size_t i = 0; i < out.t.size(); ++i)
        if (opens(out.t[i]))
            stack.push_back(i);
        else if (closes(out.t[i]))
        {
            const char want = out.t[i].text == ")" ? '(' : out.t[i].text == "]" ? '[' : '{';
            while (!stack.empty())
            {
                const auto j = stack.back();
                stack.pop_back();
                if (out.t[j].text[0] == want)
                {
                    out.match[i] = j;
                    out.match[j] = i;
                    break;
                }
            }
        }
    return out;
}
// Ends of an operand of a comparison.
bool boundary(const Token &t)
{
    static constexpr std::string_view stops[] = {";", ",", "&&", "||", "=", "?", ":", "return", "<-", "+="};
    return t.kind != 's' && (opens(t) || closes(t) || std::find(std::begin(stops), std::end(stops), t.text) != std::end(stops));
}
// Squirrel ends a statement at a line break when both sides could stand alone.
bool line_break(const Token &before, const Token &after)
{
    return before.line != after.line && (before.kind != 'p' || closes(before)) && after.kind != 'p';
}
struct Scan
{
    std::vector<Script> scripts;
    std::unordered_map<std::string, std::set<std::string>> values; // identifier -> strings it is given anywhere
    std::unordered_map<std::string, std::vector<Function>> functions;
    ScriptModelNames out;
    bool static_only = false; // follow StaticPropRui.modelName alone

    static void literals(const Script &s, std::size_t a, std::size_t b, std::set<std::string> &into)
    {
        for (; a < b; ++a)
            if (s.t[a].kind == 's' && !s.t[a].text.empty())
                into.insert(s.t[a].text);
    }
    void index(std::size_t n)
    {
        const auto &s = scripts[n];
        const auto &t = s.t;
        const auto size = t.size();
        for (std::size_t i = 0; i + 2 < size; ++i)
        {
            if (t[i].kind != 'i')
                continue;
            if (t[i].text == "function" && t[i + 1].kind == 'i' && t[i + 2].is("(") && s.match[i + 2] != none)
            {
                const auto close = s.match[i + 2];
                if (close + 1 < size && t[close + 1].is("{") && s.match[close + 1] != none)
                {
                    Function f{n, close + 1, s.match[close + 1], {}};
                    std::string last;
                    int depth = 0;
                    bool preset = false;
                    for (auto x = i + 3; x <= close; ++x)
                    {
                        if (depth == 0 && (x == close || t[x].is(",")))
                        {
                            if (x != close || !last.empty())
                                f.parameters.push_back(last);
                            last.clear();
                            preset = false;
                            continue;
                        }
                        if (opens(t[x]) || t[x].is("<"))
                            ++depth;
                        else if (closes(t[x]) || t[x].is(">"))
                            --depth;
                        else if (t[x].is("="))
                            preset = true;
                        else if (t[x].kind == 'i' && depth == 0 && !preset)
                            last = t[x].text;
                    }
                    functions[t[i + 1].text].push_back(std::move(f));
                }
                continue;
            }
            const auto &next = t[i + 1];
            if (next.is("="))
            {
                if (t[i + 2].kind == 's')
                    literals(s, i + 2, i + 3, values[t[i].text]);
                else if ((t[i + 2].is("[") || t[i + 2].is("{")) && s.match[i + 2] != none)
                    literals(s, i + 2, s.match[i + 2], values[t[i].text]);
            }
            else if (next.is(".") && i + 3 < size && t[i + 3].is("(") && s.match[i + 3] != none &&
                     (t[i + 2].is("append") || t[i + 2].is("push") || t[i + 2].is("extend")))
                literals(s, i + 3, s.match[i + 3], values[t[i].text]);
            else if (next.is("[") && s.match[i + 1] != none)
            {
                const auto e = s.match[i + 1];
                if (e + 1 < size && (t[e + 1].is("<-") || t[e + 1].is("=")))
                    literals(s, i + 1, e, values[t[i].text]);
            }
        }
    }
    using Call = std::pair<std::string, std::size_t>; // function, parameter that receives a model name
    std::vector<Call> analyse(const Function &f, const std::string &parameter)
    {
        const auto &s = scripts[f.script];
        const auto &t = s.t;
        std::unordered_set<std::string> held; // locals that hold a model name
        if (!parameter.empty())
            held.insert(parameter);
        auto &names = static_only ? out.static_names : out.names;
        auto &parts = static_only ? out.static_parts : out.parts;
        const auto model_name = [&](std::size_t x) {
            return t[x].kind == 'i' && ((!static_only && t[x].text == "GetModelName") ||
                                        (t[x].text == "modelName" && (!static_only || (x && t[x - 1].is(".")))) ||
                                        (held.contains(t[x].text) && !(x && t[x - 1].is("."))));
        };
        const auto holds = [&](std::size_t a, std::size_t b) {
            for (; a < b; ++a)
                if (model_name(a))
                    return true;
            return false;
        };
        const auto left = [&](std::size_t i) {
            auto a = i;
            while (a > f.begin)
            {
                if (a < i && line_break(t[a - 1], t[a]))
                    break;
                if (closes(t[a - 1]) && s.match[a - 1] != none)
                    a = s.match[a - 1];
                else if (boundary(t[a - 1]))
                    break;
                else
                    --a;
            }
            return a;
        };
        const auto right = [&](std::size_t i) {
            auto z = i + 1;
            while (z < f.end)
            {
                if (line_break(t[z - 1], t[z]))
                    break;
                if (opens(t[z]) && s.match[z] != none)
                    z = s.match[z] + 1;
                else if (boundary(t[z]))
                    break;
                else
                    ++z;
            }
            return z;
        };
        // The expression is the name itself (casts and case folding allowed), not a test on it or a lookup by it.
        const auto plain = [&](std::size_t a, std::size_t b) {
            std::size_t last = none;
            bool any = false;
            for (; a < b; ++a)
            {
                if (t[a].is("==") || t[a].is("!=") || t[a].is("find") || t[a].is("contains") || t[a].is("in") ||
                    t[a].is("find_olduntyped"))
                    return false;
                any |= model_name(a);
                if (t[a].kind == 'i')
                    last = a;
            }
            return any && last != none && (model_name(last) || t[last].text == "tolower");
        };
        const auto strings = [&](std::size_t a, std::size_t b, std::set<std::string> &into) {
            literals(s, a, b, into);
            for (; a < b; ++a)
                if (t[a].kind == 'i')
                    if (const auto it = values.find(t[a].text); it != values.end())
                        into.insert(it->second.begin(), it->second.end());
        };
        for (bool changed = true; changed;)
        {
            changed = false;
            for (auto i = f.begin + 2; i < f.end; ++i)
                if (t[i].is("=") && t[i - 1].kind == 'i' && !t[i - 2].is(".") && !held.contains(t[i - 1].text) &&
                    plain(i + 1, right(i)))
                    changed |= held.insert(t[i - 1].text).second;
        }
        std::vector<Call> calls;
        for (auto i = f.begin + 1; i < f.end; ++i)
        {
            const auto &x = t[i];
            if (x.kind == 's')
                continue;
            if (x.text == "==" || x.text == "!=")
            {
                const auto a = left(i), z = right(i);
                const bool l = holds(a, i), r = holds(i + 1, z);
                if (l != r)
                    l ? strings(i + 1, z, names) : strings(a, i, names);
            }
            else if (x.kind != 'i' || i + 1 >= f.end)
                continue;
            else if (x.text == "switch" && t[i + 1].is("(") && s.match[i + 1] != none && holds(i + 1, s.match[i + 1]))
            {
                const auto body = s.match[i + 1] + 1;
                if (body < f.end && t[body].is("{") && s.match[body] != none)
                    for (auto c = body; c < s.match[body]; ++c)
                        if (t[c].is("case"))
                        {
                            auto z = c + 1;
                            while (z < s.match[body] && !t[z].is(":"))
                                ++z;
                            strings(c + 1, z, names);
                        }
            }
            else if ((x.text == "find" || x.text == "contains" || x.text == "find_olduntyped") && t[i - 1].is(".") &&
                     t[i + 1].is("(") && s.match[i + 1] != none)
            {
                const auto a = left(i - 1);
                if (holds(a, i - 1))
                    strings(i + 2, s.match[i + 1], parts);
                else if (holds(i + 2, s.match[i + 1]))
                    strings(a, i - 1, names);
            }
            else if (x.text == "in")
            {
                if (holds(left(i), i))
                    strings(i + 1, right(i), names);
            }
            else if (t[i + 1].is("(") && s.match[i + 1] != none && !t[i - 1].is("function") && functions.contains(x.text))
            {
                const auto close = s.match[i + 1];
                std::size_t argument = 0;
                for (auto a = i + 2, z = a; z <= close; ++z)
                {
                    if (z < close && opens(t[z]) && s.match[z] != none)
                        z = s.match[z];
                    else if (z == close || t[z].is(","))
                    {
                        if (plain(a, z))
                            calls.push_back({x.text, argument});
                        a = z + 1;
                        ++argument;
                    }
                }
            }
        }
        return calls;
    }
    void run()
    {
        for (std::size_t n = 0; n < scripts.size(); ++n)
            index(n);
        follow();
        static_only = true;
        follow();
    }
    void follow()
    {
        std::vector<Call> work;
        std::set<Call> seen;
        const auto queue = [&](const std::vector<Call> &calls) {
            for (const auto &c : calls)
                if (seen.insert(c).second)
                    work.push_back(c);
        };
        for (const auto &[name, list] : functions)
            for (const auto &f : list)
                queue(analyse(f, {}));
        while (!work.empty())
        {
            const auto [name, argument] = work.back();
            work.pop_back();
            for (const auto &f : functions.at(name))
                if (argument < f.parameters.size() && !f.parameters[argument].empty())
                    queue(analyse(f, f.parameters[argument]));
        }
    }
};
std::vector<std::string> shipped_scripts(const std::filesystem::path &game)
{
    std::vector<std::string> out;
    if (game.empty())
        return out;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (auto it = std::filesystem::recursive_directory_iterator(game / "platform" / "scripts" / "vscripts", ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
    {
        const auto ext = it->path().extension();
        const auto name = it->path().filename().generic_u8string();
        if (!it->is_regular_file(ec) || (ext != ".nut" && ext != ".gnut") || name.find(u8".bak") != name.npos ||
            name.find(u8".before") != name.npos)
            continue;
        files.push_back(it->path());
    }
    // The files are read on all workers, each into its place in the order the folders gave them.
    out.resize(files.size());
    map_parallel_for(files.size(), {}, [&](std::size_t i) {
        std::ifstream in(files[i], std::ios::binary);
        out[i].assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    });
    return out;
}
} // namespace

static bool compared_in(const std::set<std::string> &names, const std::set<std::string> &parts, std::string_view model)
{
    const auto name = model_text(std::string(model));
    return names.contains(name) ||
           std::any_of(parts.begin(), parts.end(), [&](const auto &p) { return name.find(p) != name.npos; });
}
bool ScriptModelNames::compares(std::string_view model) const
{
    return compared_in(names, parts, model);
}
bool ScriptModelNames::compares_static_prop(std::string_view model) const
{
    return compared_in(static_names, static_parts, model);
}
ScriptModelNames scan_script_model_names(const std::vector<std::string> &scripts)
{
    Scan scan;
    // A script is cut into its tokens on its own, so the scripts are cut on all workers and kept in their order.
    scan.scripts.resize(scripts.size());
    map_parallel_for(scripts.size(), {}, [&](std::size_t i) { scan.scripts[i] = lex(scripts[i]); });
    scan.run();
    return std::move(scan.out);
}
std::shared_ptr<const ScriptModelNames> compared_model_names(const Document &document, const std::filesystem::path &game)
{
    static std::mutex lock;
    static std::map<std::filesystem::path, std::shared_ptr<const ScriptModelNames>> cache;
    if (!document.scripts.empty())
    {
        auto scripts = shipped_scripts(game);
        for (const auto &s : document.scripts)
            scripts.push_back(s.text);
        return std::make_shared<const ScriptModelNames>(scan_script_model_names(scripts));
    }
    std::lock_guard guard(lock);
    auto &found = cache[game];
    if (!found)
        found = std::make_shared<const ScriptModelNames>(scan_script_model_names(shipped_scripts(game)));
    return found;
}
std::shared_ptr<const ScriptModelNames> compared_model_names(const Document &document)
{
    return compared_model_names(document, environment_game_folder());
}
void test_script_model_names()
{
    const auto found = scan_script_model_names(
        {"const asset DRONE = $\"mdl/a/Drone.rmdl\"\n"
         "bool function IsDrone( entity e )\n{\n return e.GetModelName().tolower() == DRONE.tolower()\n}\n",
         "void function OnEnum( StaticPropRui info )\n{\n switch( info.modelName )\n {\n"
         "  case \"mdl/b\\\\screen.rmdl\": // \"mdl/not/this.rmdl\"\n   break\n }\n}\n",
         "void function Init( entity door )\n{\n array valid = [ \"mdl/c/door.rmdl\" ]\n"
         " valid.append( \"mdl/c/late.rmdl\" )\n if ( valid.contains( string( door.GetModelName() ) ) )\n  return\n"
         " string m = string( door.GetModelName() )\n Helper( 1, m )\n if ( m.find( \"lock_large\" ) != -1 )\n"
         "  return\n door.SetModel( \"mdl/c/only_set.rmdl\" )\n}\n"
         "void function Helper( int n, string model )\n{\n if ( model != \"mdl/d/passed.rmdl\" )\n  return\n}\n"});
    for (const char *name : {"mdl/a/drone.rmdl", "mdl/b/screen.rmdl", "mdl/b\\screen.rmdl", "mdl/c/door.rmdl",
                             "mdl/c/late.rmdl", "mdl/d/passed.rmdl", "mdl/x/door_lock_large_01.rmdl"})
        if (!found.compares(name))
            throw Error(std::string("Compared model name was not found: ") + name);
    for (const char *name : {"mdl/not/this.rmdl", "mdl/c/only_set.rmdl", "mdl/other.rmdl"})
        if (found.compares(name))
            throw Error(std::string("Model name is not compared by a script: ") + name);
    if (!found.compares_static_prop("mdl/b/screen.rmdl"))
        throw Error("Compared static prop model name was not found");
    for (const char *name : {"mdl/a/drone.rmdl", "mdl/c/door.rmdl", "mdl/d/passed.rmdl", "mdl/x/door_lock_large_01.rmdl"})
        if (found.compares_static_prop(name))
            throw Error(std::string("Entity model comparison was taken for a static prop: ") + name);
}
} // namespace rsr::map
