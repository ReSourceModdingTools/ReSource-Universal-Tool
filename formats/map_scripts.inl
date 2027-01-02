// Map scripts (formats/map_scripts.hpp). Included once from map_project_io.cpp.
#include "formats/map_scripts.hpp"
#include "formats/map_npc_authoring.hpp"
#include "formats/map_path_eval.hpp"
#include "formats/model_metadata.hpp"
#include "formats/rpak.hpp"
#include "foundation/core.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/rb_profile.hpp"
#include "formats/map_trigger_compile.hpp"
#include "formats/map_places.hpp"
#include "formats/rb_triggers_profile.hpp"
#include "formats/rb_triggers_catalog.hpp"
#include "formats/asset_locator.hpp"
#include "formats/ui_preview.hpp"
#include "foundation/guid.hpp"
#include "modules/ReBuild/map_tool_contents.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "foundation/squirrel_compile.hpp"
#include "rb_ai_navigation.hpp"
#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <tuple>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <chrono>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace rsr::map::map_scripts
{
namespace
{
[[noreturn]] void fail(const std::string &why)
{
    throw std::runtime_error(why);
}
bool realm_valid(std::string_view realm)
{
    return std::find(realms.begin(), realms.end(), realm) != realms.end();
}
bool kind_valid(std::string_view kind)
{
    return std::find(binding_kinds.begin(), binding_kinds.end(), kind) != binding_kinds.end();
}
bool has_server(std::string_view realm)
{
    return realm.find("SERVER") != std::string_view::npos;
}
bool has_client(std::string_view realm)
{
    return realm.find("CLIENT") != std::string_view::npos;
}
bool safe_relative(std::string_view name)
{
    if (name.empty() || name.front() == '/' || name.back() == '/' || name.find("..") != name.npos ||
        name.find("//") != name.npos)
        return false;
    for (char c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '/'))
            return false;
    return name.ends_with(".nut") || name.ends_with(".gnut");
}
// Squirrel string literal body.
std::string squirrel_string(std::string_view s)
{
    std::string out = "\"";
    for (char c : s)
        if (c == '"' || c == '\\')
            out += '\\', out += c;
        else if (c == '\n')
            out += "\\n";
        else if (c == '\r' || c == '\t')
            out += ' ';
        else
            out += c;
    return out + '"';
}
std::vector<double> numbers(std::string_view text, std::size_t count, const std::string &what)
{
    std::vector<double> out;
    std::string copy(text);
    const char *p = copy.c_str();
    while (*p)
    {
        while (*p == ' ' || *p == '\t')
            ++p;
        if (!*p)
            break;
        char *end{};
        double v = std::strtod(p, &end);
        if (end == p || !std::isfinite(v))
            fail(what + " is not a list of numbers: \"" + copy + "\"");
        out.push_back(v);
        p = end;
    }
    if (out.size() != count)
        fail(what + " needs " + std::to_string(count) + " numbers: \"" + copy + "\"");
    return out;
}
std::string number(double v)
{
    char b[64];
    std::snprintf(b, sizeof b, "%.9g", v);
    std::string s = b;
    if (s.find_first_of(".eE") == s.npos)
        s += ".0";
    return s;
}
std::string vector_literal(const std::vector<double> &v)
{
    return "<" + number(v[0]) + ", " + number(v[1]) + ", " + number(v[2]) + ">";
}
std::string stem_identifier(std::string_view name)
{
    auto slash = name.rfind('/');
    if (slash != name.npos)
        name.remove_prefix(slash + 1);
    name = name.substr(0, name.find('.'));
    std::string out;
    bool upper = true;
    for (char c : name)
        if (std::isalnum(static_cast<unsigned char>(c)))
        {
            out += upper ? char(std::toupper(static_cast<unsigned char>(c))) : c;
            upper = false;
        }
        else
            upper = true;
    if (out.empty() || std::isdigit(static_cast<unsigned char>(out.front())))
        out = "Script" + out;
    return out;
}
const MapScript *find_script(const std::vector<MapScript> &scripts, std::string_view name)
{
    for (const auto &s : scripts)
        if (!s.level && s.name == name)
            return &s;
    return nullptr;
}
std::string level_prefix(std::string_view realm)
{
    return realm == "SERVER" ? "" : realm == "CLIENT" ? "cl_" : "sh_";
}
}

std::size_t bytes(const std::vector<MapScript> &scripts)
{
    std::size_t n = scripts.capacity() * sizeof(MapScript);
    for (const auto &s : scripts)
        n += s.name.capacity() + s.realm.capacity() + s.text.capacity();
    return n;
}
bool identifier(std::string_view s)
{
    if (s.empty() || std::isdigit(static_cast<unsigned char>(s.front())))
        return false;
    return std::all_of(s.begin(), s.end(),
                       [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}
bool validate(const std::vector<MapScript> &scripts, std::string &error)
{
    std::set<std::string> names, level_realms;
    for (const auto &s : scripts)
    {
        if (!realm_valid(s.realm))
            return error = "Script \"" + display_name(s) + "\" has an unsupported realm \"" + s.realm + "\"", false;
        if (s.text.find('\0') != std::string::npos)
            return error = "Script \"" + display_name(s) + "\" contains a NUL byte", false;
        if (s.level)
        {
            if (!level_realms.insert(s.realm).second)
                return error = "The map has two " + s.realm + " level scripts", false;
            continue;
        }
        if (!safe_relative(s.name))
            return error = "Script name \"" + s.name +
                           "\" must be a relative .nut/.gnut path of letters, digits, _ - . and /",
                   false;
        if (!names.insert(s.name).second)
            return error = "Two scripts are named \"" + s.name + "\"", false;
    }
    error.clear();
    return true;
}
std::string compiled_path(const MapScript &s, std::string_view map)
{
    if (s.level)
        return "mp/levels/" + level_prefix(s.realm) + std::string(map) + ".nut";
    return "mp/levels/" + std::string(map) + "/" + s.name;
}
std::string display_name(const MapScript &s)
{
    if (s.level)
        return s.realm == "SERVER" ? "Server level script" : s.realm == "CLIENT" ? "Client level script"
                                                                                  : "Shared level script";
    return s.name;
}
MapScript level_template(std::string_view realm)
{
    MapScript s;
    s.level = true;
    s.realm = realm;
    if (realm == "SERVER")
        s.text = "// Server level script, loaded only on this map (scripts/levels/<map>.rson), like shipped "
                 "mp/levels/<map>.nut.\n\nglobal function CodeCallback_MapInit\n\nvoid function "
                 "CodeCallback_MapInit()\n{\n    // Generated by ReBuild: entity bindings, precache and companion "
                 "inits.\n    ResourceMap_ServerInit()\n\n    // Precache assets, register signals and add spawn "
                 "callbacks here.\n}\n";
    else if (realm == "CLIENT")
        s.text = "// Client level script, loaded only on this map, like shipped mp/levels/cl_<map>.nut.\n\nglobal "
                 "function ClientCodeCallback_MapInit\n\nvoid function ClientCodeCallback_MapInit()\n{\n    // "
                 "Generated by ReBuild: entity bindings, precache, world RUIs and companion inits.\n    "
                 "ResourceMap_ClientInit()\n}\n";
    else
        s.text = "// Shared level script (server and client), loaded only on this map, like shipped "
                 "mp/levels/sh_<map>.nut.\n";
    return s;
}
bool attach_entity_script(Editor &editor, ObjectId id, std::string name, std::string_view kind, std::string &error)
{
    try
    {
        if (!kind_valid(kind))
            fail("Unsupported binding \"" + std::string(kind) + "\"");
        if (!safe_relative(name))
            fail("Script name must be a relative .nut/.gnut path of letters, digits, _ - . and /");
        Document next = editor.document();
        auto it = std::find_if(next.entities.begin(), next.entities.end(), [&](const Entity &e) { return e.id == id; });
        if (it == next.entities.end())
            fail("The entity no longer exists");
        if (kind == "editorclass" && it->property("editorclass").empty())
            fail("Set the entity's editorclass first, or bind by script_name");
        const auto stem = stem_identifier(name);
        if (!find_script(next.scripts, name))
        {
            MapScript s;
            s.name = name;
            s.realm = "SERVER || CLIENT";
            s.text = "// Entity script (ReBuild). Bound by " + std::string(kind) +
                     "; the generated map init registers these callbacks.\n\n#if SERVER\nglobal function " + stem +
                     "_OnServerSpawned\n\nvoid function " + stem +
                     "_OnServerSpawned( entity ent )\n{\n}\n#endif\n\n#if CLIENT\nglobal function " + stem +
                     "_OnClientCreated\n\nvoid function " + stem + "_OnClientCreated( entity ent )\n{\n}\n#endif\n";
            next.scripts.push_back(std::move(s));
        }
        if ((kind == "script_name" || kind == "targetname") && it->property(std::string(kind)).empty())
            it->set_property(std::string(kind), "resource_" + stem + "_" + std::to_string(id));
        it->set_property(std::string(script_key), name);
        it->set_property(std::string(bind_key), std::string(kind));
        const auto *script = find_script(next.scripts, name);
        it->set_property(std::string(server_callback_key),
                         has_server(script->realm) ? stem + "_OnServerSpawned" : std::string());
        it->set_property(std::string(client_callback_key),
                         has_client(script->realm) && kind != "editorclass" ? stem + "_OnClientCreated"
                                                                             : std::string());
        std::erase_if(it->properties, [](const auto &kv) { return kv.second.empty() && kv.first.starts_with("_resource_script"); });
        if (!validate(next.scripts, error))
            return false;
        return editor.apply_document(std::move(next), error);
    }
    catch (const std::exception &e)
    {
        error = e.what();
        return false;
    }
}
bool detach_entity_script(Editor &editor, ObjectId id, std::string &error)
{
    Document next = editor.document();
    auto it = std::find_if(next.entities.begin(), next.entities.end(), [&](const Entity &e) { return e.id == id; });
    if (it == next.entities.end())
        return error = "The entity no longer exists", false;
    std::erase_if(it->properties, [](const auto &kv) { return kv.first.starts_with("_resource_script"); });
    return editor.apply_document(std::move(next), error);
}

// ---- Shipped binding catalog ---------------------------------------------------------------------------------
namespace
{
struct RsonEntry
{
    std::string realm, file;
};
std::vector<RsonEntry> read_rson(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    std::vector<RsonEntry> out;
    std::string line, realm;
    bool list = false, block = false;
    while (std::getline(in, line))
    {
        if (block)
        {
            if (line.find("*/") != line.npos)
                block = false;
            continue;
        }
        if (auto c = line.find("/*"); c != line.npos && line.find("*/") == line.npos)
        {
            block = true;
            line.resize(c);
        }
        if (auto c = line.find("//"); c != line.npos)
            line.resize(c);
        auto t = line;
        t.erase(0, t.find_first_not_of(" \t\r"));
        t.erase(t.find_last_not_of(" \t\r") + 1);
        if (t.empty())
            continue;
        if (t.starts_with("When:"))
        {
            auto a = t.find('"'), b = t.rfind('"');
            realm = a != t.npos && b > a ? t.substr(a + 1, b - a - 1) : "";
            realm.erase(0, realm.find_first_not_of(' '));
            realm.erase(realm.find_last_not_of(' ') + 1);
        }
        else if (t == "[")
            list = true;
        else if (t == "]")
            list = false;
        else if (list)
        {
            std::replace(t.begin(), t.end(), '\\', '/');
            out.push_back({realm, t});
        }
    }
    return out;
}
// Realm of a registration from the innermost #if naming SERVER or CLIENT, else the file's own realm.
std::string realm_of(const std::vector<std::string> &conditions, const std::string &file_realm)
{
    for (auto it = conditions.rbegin(); it != conditions.rend(); ++it)
    {
        bool s = it->find("SERVER") != it->npos, c = it->find("CLIENT") != it->npos;
        if (s && c)
            return "SERVER || CLIENT";
        if (s)
            return "SERVER";
        if (c)
            return "CLIENT";
    }
    bool s = has_server(file_realm), c = has_client(file_realm);
    return s && c ? "SERVER || CLIENT" : s ? "SERVER" : c ? "CLIENT" : "SERVER || CLIENT";
}
}
bool Catalog::matches(const Binding &b, const Entity &e) const
{
    if (!b.classname.empty() && e.property("classname") != b.classname)
        return false;
    if (b.kind == "editorclass")
        return e.property("editorclass") == b.editorclass;
    if (b.kind == "script_name")
        return e.property("script_name") == b.value;
    if (b.kind == "targetname")
        return e.property("targetname") == b.value;
    return b.kind == "classname";
}
std::vector<const Binding *> Catalog::for_entity(const Entity &e) const
{
    std::vector<const Binding *> out;
    for (const auto &b : bindings)
        if (matches(b, e))
            out.push_back(&b);
    return out;
}
// Who runs what in the compiled scripts: names each script refers to (called or passed by name, as gamemodes pass their
// init functions), and the functions each function calls. Comments, strings, definitions and members are not references.
struct ScriptCalls
{
    struct Function
    {
        std::set<std::string> calls; // keys of functions
        bool global{}, no_argument{}, registers{};
    };
    std::map<std::string, Function> functions; // global: name; file-local: file + newline + name
    std::set<std::string> references, base_references;
    std::set<std::string> words, literals; // names and "texts" in the code of the scripts loaded on every map

    // One-time registrations of the script API: running the same one twice is an error or a duplicate handler.
    static bool registration_api(std::string_view name)
    {
        return name.starts_with("Register") || name.starts_with("Remote_Register") ||
               (name.starts_with("Add") && name.find("Callback") != name.npos);
    }
    void add(const std::string &file, const std::vector<std::string> &lines, bool base)
    {
        struct Token
        {
            std::string text;
            int depth;
            bool call, member, empty_arguments;
        };
        std::vector<Token> tokens;
        bool block = false;
        int depth = 0;
        for (const auto &line : lines)
        {
            if (!block)
                if (auto first = line.find_first_not_of(" \t"); first != line.npos && line[first] == '#')
                    continue; // preprocessor
            for (std::size_t i = 0; i < line.size();)
            {
                const char c = line[i], next = i + 1 < line.size() ? line[i + 1] : '\0';
                if (block)
                {
                    block = !(c == '*' && next == '/');
                    i += block ? 1 : 2;
                }
                else if (c == '/' && next == '/')
                    break;
                else if (c == '/' && next == '*')
                    block = true, i += 2;
                else if (c == '"')
                {
                    const auto from = i + 1;
                    for (++i; i < line.size() && line[i] != '"'; i += line[i] == '\\' ? 2 : 1)
                        ;
                    if (base)
                        literals.insert(line.substr(from, std::min(i, line.size()) - from));
                    ++i;
                }
                else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_')
                {
                    auto j = i;
                    while (j < line.size() && (std::isalnum(static_cast<unsigned char>(line[j])) || line[j] == '_'))
                        ++j;
                    const auto open = line.find_first_not_of(" \t", j);
                    const bool call = open != line.npos && line[open] == '(';
                    const auto inside = call ? line.find_first_not_of(" \t", open + 1) : line.npos;
                    tokens.push_back({line.substr(i, j - i), depth, call, i > 0 && line[i - 1] == '.',
                                      inside != line.npos && line[inside] == ')'});
                    i = j;
                }
                else
                {
                    depth += c == '{' ? 1 : c == '}' ? -1 : 0;
                    ++i;
                }
            }
        }
        if (base)
            for (const auto &t : tokens)
                words.insert(t.text);
        // Definitions first: a name the file defines for itself is not a reference to another file's global.
        std::map<std::string, std::string> own; // name -> key
        std::set<std::string> declared;
        for (std::size_t i = 2; i < tokens.size(); ++i)
            if (tokens[i - 1].text == "function" && tokens[i - 2].text == "global")
                declared.insert(tokens[i].text);
        const auto defines = [&](std::size_t i) {
            return i > 0 && tokens[i].depth == 0 && tokens[i].call && tokens[i - 1].text == "function";
        };
        for (std::size_t i = 0; i < tokens.size(); ++i)
            if (defines(i))
            {
                const auto &name = tokens[i].text;
                const bool global = declared.contains(name);
                auto key = global ? name : file + '\n' + name;
                auto &f = functions[key];
                f.global = global;
                f.no_argument = tokens[i].empty_arguments;
                own[name] = std::move(key);
            }
        std::string current;
        for (std::size_t i = 0; i < tokens.size(); ++i)
        {
            const auto &t = tokens[i];
            if (defines(i))
            {
                current = own[t.text];
                continue;
            }
            if (t.member || (i > 0 && tokens[i - 1].text == "function"))
                continue;
            const auto mine = own.find(t.text);
            if (mine == own.end() || (declared.contains(t.text) && mine->second != current))
            {
                references.insert(t.text);
                if (base)
                    base_references.insert(t.text);
            }
            if (t.depth > 0 && t.call && !current.empty())
            {
                if (registration_api(t.text))
                    functions[current].registers = true;
                functions[current].calls.insert(mine == own.end() ? t.text : mine->second);
            }
        }
    }
    // The init and every global no-argument registering function it reaches through calls.
    std::set<std::string> runs(const std::string &init) const
    {
        std::set<std::string> visited, out{init};
        std::vector<std::string> work{init};
        while (!work.empty())
        {
            const auto name = std::move(work.back());
            work.pop_back();
            if (!visited.insert(name).second)
                continue;
            const auto f = functions.find(name);
            if (f == functions.end())
                continue; // engine function
            if (f->second.global && f->second.no_argument && f->second.registers)
                out.insert(name);
            work.insert(work.end(), f->second.calls.begin(), f->second.calls.end());
        }
        return out;
    }
};
std::shared_ptr<const Catalog> shipped_catalog(const std::filesystem::path &game)
{
    static std::mutex lock;
    static std::map<std::filesystem::path, std::shared_ptr<const Catalog>> cache;
    std::lock_guard guard(lock);
    if (auto it = cache.find(game); it != cache.end())
        return it->second;
    auto catalog = std::make_shared<Catalog>();
    catalog->root = game / "platform" / "scripts";
    const auto vscripts = catalog->root / "vscripts";
    std::error_code ec;
    if (game.empty() || !std::filesystem::is_directory(vscripts, ec))
        return cache[game] = nullptr;
    std::map<std::string, std::string> base; // file -> realm
    for (auto &entry : read_rson(vscripts / "scripts.rson"))
        base[entry.file] = entry.realm;
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> level_files;
    for (auto it = std::filesystem::directory_iterator(catalog->root / "levels", ec);
         !ec && it != std::filesystem::directory_iterator(); it.increment(ec))
        if (it->path().extension() == ".rson")
        {
            const auto map = it->path().stem().string();
            for (auto &entry : read_rson(it->path()))
                level_files[entry.file].push_back({map, entry.realm});
        }
    // Pass 1: string constants (global const string NAME = "value"), so registrations using them resolve.
    struct Source
    {
        std::string rel;
        std::filesystem::path path;
        std::vector<std::string> lines;
        std::vector<std::pair<std::string, std::string>> constants;
    };
    // Each file is read on its own, on all cores; what the files say is put together in their order.
    std::vector<Source> sources;
    std::map<std::string, std::string> constants;
    static const std::regex constant(R"((?:global\s+)?const\s+string\s+(\w+)\s*=\s*"([^"]*)\")");
    for (auto it = std::filesystem::recursive_directory_iterator(vscripts, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec))
    {
        const auto ext = it->path().extension();
        if (!it->is_regular_file(ec) || (ext != ".nut" && ext != ".gnut"))
            continue;
        Source src;
        src.rel = std::filesystem::relative(it->path(), vscripts, ec).generic_string();
        src.path = it->path();
        sources.push_back(std::move(src));
    }
    map_parallel_for(sources.size(), {}, [&](std::size_t file) {
        auto &src = sources[file];
        std::ifstream in(src.path, std::ios::binary);
        std::string line;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            std::smatch m;
            if (line.find("const") != line.npos && std::regex_search(line, m, constant))
                src.constants.emplace_back(m[1], m[2]);
            src.lines.push_back(std::move(line));
        }
    });
    for (const auto &src : sources)
        for (const auto &[name, value] : src.constants)
            constants.emplace(name, value);
    auto resolve = [&](std::string arg) -> std::string {
        arg.erase(0, arg.find_first_not_of(" \t"));
        arg.erase(arg.find_last_not_of(" \t") + 1);
        if (arg.size() >= 2 && arg.front() == '"' && arg.back() == '"')
            return arg.substr(1, arg.size() - 2);
        if (auto it = constants.find(arg); it != constants.end())
            return it->second;
        return {};
    };
    static const std::regex function_head(R"(^\s*(?:[\w<>,\s]+?\s)?function\s+(\w+)\s*\(([^)]*)\))");
    static const std::regex global_decl(R"(^\s*global\s+function\s+(\w+))");
    struct Call
    {
        const char *api;
        std::string kind;
        int arguments; // 1: (value, ...), 2: (classname, editorclass, ...)
    };
    // Registration and lookup APIs of the shipped S3 scripts, and the binding key each one reads.
    static const Call calls[] = {{"AddSpawnCallback_ScriptName", "script_name", 1},
                                 {"GetEntArrayByScriptName", "script_name", 1},
                                 {"GetEntByScriptName", "script_name", 1},
                                 {"AddSpawnCallbackEditorClass", "editorclass", 2},
                                 {"AddSpawnCallback", "classname", 1},
                                 {"AddCreateCallback", "classname", 1},
                                 {"GetEntArrayByClass_Expensive", "classname", 1},
                                 {"GetEntArrayByName_Expensive", "targetname", 1},
                                 {"GetEntByName", "targetname", 1}};
    std::set<std::string> base_globals, level_globals;
    std::vector<std::map<std::string, std::string>> init_candidates; // per catalog binding
    ScriptCalls script_calls;
    const auto compiled = [&](const Source &src) { // by any VM
        return src.rel.find(".bak") == std::string::npos && src.rel.find(".before") == std::string::npos &&
               (base.contains(src.rel) || level_files.contains(src.rel));
    };
    struct Read
    {
        std::set<std::string> globals;
        std::vector<Binding> bindings;
        std::vector<std::map<std::string, std::string>> candidates;
    };
    std::vector<Read> read(sources.size());
    // The first part follows the calls between all files, the others read 1 file each.
    map_parallel_for(sources.size() + 1, {}, [&](std::size_t job) {
        if (!job)
        {
            for (const auto &src : sources)
                if (compiled(src))
                    script_calls.add(src.rel, src.lines, base.contains(src.rel));
            return;
        }
        const auto &src = sources[job - 1];
        if (!compiled(src))
            return;
        const auto in_base = base.find(src.rel);
        const auto in_levels = level_files.find(src.rel);
        std::set<std::tuple<std::string, std::string, std::string, std::string>> seen;
        const std::string file_realm =
            in_base != base.end() ? in_base->second : in_levels->second.front().second;
        auto &globals = read[job - 1].globals;
        bool map_entry = false;
        std::map<std::string, bool> no_argument;
        std::map<std::string, std::set<std::string>> callers; // callee -> functions calling it
        std::vector<std::string> conditions, function_names;
        std::vector<Binding> file_bindings;
        std::map<std::string, std::string> function_realm;
        std::string current;
        for (const auto &line : src.lines)
        {
            std::smatch m;
            if (line.find("function") == std::string::npos)
                continue;
            if (std::regex_search(line, m, global_decl))
                globals.insert(m[1]);
            else if (std::regex_search(line, m, function_head))
            {
                current = m[1];
                map_entry |= current.find("CodeCallback_") != std::string::npos && current.find("MapInit") != std::string::npos;
                auto params = m[2].str();
                no_argument[current] = params.find_first_not_of(" \t") == std::string::npos;
                function_names.push_back(current);
            }
        }
        for (const auto &line : src.lines)
        {
            auto t = line;
            t.erase(0, t.find_first_not_of(" \t"));
            if (t.starts_with("//"))
                continue;
            std::smatch m;
            if (t.starts_with("#if"))
                conditions.push_back(t);
            else if (t.starts_with("#else") && !conditions.empty())
            {
                auto c = conditions.back();
                conditions.back() = c.find("SERVER") != c.npos && c.find("CLIENT") == c.npos   ? "#if CLIENT"
                                    : c.find("CLIENT") != c.npos && c.find("SERVER") == c.npos ? "#if SERVER"
                                                                                               : "#if";
            }
            else if (t.starts_with("#endif") && !conditions.empty())
                conditions.pop_back();
            else if (t.find("function") != std::string::npos && std::regex_search(line, m, function_head))
            {
                current = m[1];
                function_realm[current] = realm_of(conditions, file_realm);
            }
            if (current.empty())
                continue;
            // Calls and references (callbacks passed by name) both make current an ancestor of name.
            if (t.find("function ") == std::string::npos)
                for (const auto &name : function_names)
                    for (auto at = t.find(name); name != current && at != t.npos; at = t.find(name, at + 1))
                        if ((!at || !(std::isalnum(static_cast<unsigned char>(t[at - 1])) || t[at - 1] == '_')) &&
                            (at + name.size() == t.size() ||
                             !(std::isalnum(static_cast<unsigned char>(t[at + name.size()])) ||
                               t[at + name.size()] == '_')))
                        {
                            callers[name].insert(current);
                            break;
                        }
            for (const auto &call : calls)
            {
                auto at = t.find(std::string(call.api) + "(");
                if (at == t.npos)
                    continue;
                // Exact API name: the preceding character must not extend the identifier.
                if (at && (std::isalnum(static_cast<unsigned char>(t[at - 1])) || t[at - 1] == '_'))
                    continue;
                auto open = t.find('(', at), close = t.find(')', open);
                auto args = t.substr(open + 1, close == t.npos ? t.npos : close - open - 1);
                std::vector<std::string> parts;
                std::string part;
                for (char c : args)
                    if (c == ',')
                        parts.push_back(part), part.clear();
                    else
                        part += c;
                parts.push_back(part);
                Binding b;
                b.kind = call.kind;
                if (call.arguments == 2)
                {
                    if (parts.size() < 2)
                        continue;
                    b.classname = resolve(parts[0]);
                    b.editorclass = resolve(parts[1]);
                    if (b.classname.empty() || b.editorclass.empty())
                        continue;
                }
                else if (call.kind == "classname")
                {
                    b.classname = resolve(parts[0]);
                    if (b.classname.empty())
                        continue;
                }
                else
                {
                    b.value = resolve(parts[0]);
                    if (b.value.empty())
                        continue;
                }
                if (!seen.emplace(b.kind, b.classname, b.editorclass, b.value).second)
                    continue;
                b.file = src.rel;
                b.function = current;
                b.api = call.api;
                if (std::string_view(call.api).starts_with("Add") && parts.size() >= 2)
                {
                    auto handler = parts.back();
                    handler.erase(0, handler.find_first_not_of(" \t"));
                    handler.erase(handler.find_last_not_of(" \t") + 1);
                    if (identifier(handler))
                        b.handler = handler;
                }
                b.realm = realm_of(conditions, file_realm);
                b.base = in_base != base.end();
                b.map_entry = map_entry;
                if (in_levels != level_files.end())
                    b.levels = in_levels->second;
                file_bindings.push_back(std::move(b));
            }
        }
        // Init candidates: the topmost global no-argument ancestors of the registering function within the file
        // (nothing in the file calls or references them), i.e. the entries other scripts call.
        for (auto &b : file_bindings)
        {
            std::set<std::string> visited;
            std::map<std::string, std::string> candidates; // init -> realm
            std::vector<std::string> stack{b.function};
            while (!stack.empty())
            {
                auto f = stack.back();
                stack.pop_back();
                if (!visited.insert(f).second)
                    continue;
                auto it = callers.find(f);
                if ((it == callers.end() || it->second.empty()) && globals.contains(f) && no_argument[f] &&
                    f.find("CodeCallback_") == std::string::npos)
                    candidates.emplace(f, function_realm[f]);
                if (it != callers.end())
                    stack.insert(stack.end(), it->second.begin(), it->second.end());
            }
            read[job - 1].candidates.push_back(std::move(candidates));
        }
        read[job - 1].bindings = std::move(file_bindings);
    });
    for (std::size_t file = 0; file < sources.size(); ++file)
    {
        (base.contains(sources[file].rel) ? base_globals : level_globals)
            .insert(read[file].globals.begin(), read[file].globals.end());
        std::move(read[file].candidates.begin(), read[file].candidates.end(), std::back_inserter(init_candidates));
        std::move(read[file].bindings.begin(), read[file].bindings.end(), std::back_inserter(catalog->bindings));
    }
    // The init of a binding is the candidate the game itself runs, else one that some shipped script runs. A function
    // no script refers to (console and debug commands) is no init.
    for (std::size_t i = 0; i < catalog->bindings.size(); ++i)
    {
        auto &b = catalog->bindings[i];
        for (const bool game : {true, false})
            for (const auto &[name, realm] : init_candidates[i])
                if (b.init.empty() && (game ? script_calls.base_references : script_calls.references).contains(name))
                    b.init = name, b.init_realm = realm, b.init_global = game;
        if (b.init.empty() || b.init_global)
            continue;
        b.init_runs = script_calls.runs(b.init);
        for (const auto &f : b.init_runs)
            if (b.init_blocked.empty() && script_calls.base_references.contains(f))
                b.init_blocked = f;
    }
    catalog->words = std::move(script_calls.words);
    catalog->literals = std::move(script_calls.literals);
    for (const auto &g : level_globals)
        if (!base_globals.contains(g))
            catalog->level_only_globals.insert(g);
    std::sort(catalog->bindings.begin(), catalog->bindings.end(), [](const Binding &a, const Binding &b) {
        return std::tie(a.kind, a.classname, a.editorclass, a.value, a.file) <
               std::tie(b.kind, b.classname, b.editorclass, b.value, b.file);
    });
    return cache[game] = catalog;
}
std::shared_ptr<const Catalog> shipped_catalog()
{
    return shipped_catalog(environment_game_folder());
}
bool apply_binding(Editor &editor, ObjectId id, const Binding &b, std::string &error)
{
    Document next = editor.document();
    auto it = std::find_if(next.entities.begin(), next.entities.end(), [&](const Entity &e) { return e.id == id; });
    if (it == next.entities.end())
        return error = "The entity no longer exists", false;
    if (!b.classname.empty())
        it->set_property("classname", b.classname);
    if (b.kind == "editorclass")
        it->set_property("editorclass", b.editorclass);
    else if (b.kind == "script_name" || b.kind == "targetname")
        it->set_property(b.kind, b.value);
    return editor.apply_document(std::move(next), error);
}

// ---- Shipped handler extraction --------------------------------------------------------------------------------
// A handler that lives only in another map's own level script (which defines that map's MapInit and cannot be
// loaded elsewhere) is copied into this map's generated script: the handler, every same-file function and constant it
// reaches, renamed with a per-file prefix so nothing collides. Refused when it calls globals that only other
// level-only scripts define (the copy would not compile).
namespace
{
struct Extracted
{
    // Renamed declarations and functions, keyed by (source file, offset): one copy each, in source order.
    std::map<std::pair<std::string, std::size_t>, std::string> pieces;
    std::string root;                    // renamed root function
    std::set<std::string> literals;      // string literals inside the closure
    std::set<std::string> created;       // CreateEntity( "<class>" ) classes
    std::vector<std::string> precache;   // the source file's Precache* calls for assets the closure uses
};
std::string read_text(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::erase(text, '\r');
    return text;
}
// Identifier tokens outside strings and comments, with their offsets.
template <class Fn> void each_token(std::string_view text, Fn &&fn)
{
    for (std::size_t i = 0; i < text.size();)
    {
        char c = text[i];
        if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
        {
            i = text.find('\n', i);
            if (i == text.npos)
                return;
            continue;
        }
        if (c == '"')
        {
            auto j = i + 1;
            while (j < text.size() && text[j] != '"')
                j += text[j] == '\\' ? 2 : 1;
            fn(std::string_view{}, i, std::string_view(text).substr(i + 1, std::min(j, text.size()) - i - 1));
            i = j + 1;
            continue;
        }
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_')
        {
            auto j = i;
            while (j < text.size() && (std::isalnum(static_cast<unsigned char>(text[j])) || text[j] == '_'))
                ++j;
            fn(text.substr(i, j - i), i, std::string_view{});
            i = j;
            continue;
        }
        ++i;
    }
}
std::optional<Extracted> extract_shipped(const Catalog &catalog, const std::string &file, const std::string &root)
{
    const auto text = read_text(catalog.root / "vscripts" / file);
    if (text.empty())
        return std::nullopt;
    struct Span
    {
        std::size_t begin, end;
    };
    // declarations: the file's own structs (including its anonymous "file" struct), enums and variables.
    std::map<std::string, Span> functions, constants, declarations;
    std::set<std::string> blocks; // declarations that are struct or enum bodies
    static const std::regex head(R"(^[ \t]*(?:[\w<>,]+[ \t]+)?function[ \t]+(\w+)[ \t]*\()");
    static const std::regex constant(R"(^[ \t]*(?:global[ \t]+)?const[ \t]+(?:[\w<>]+[ \t]+)?(\w+)[ \t]*=)");
    static const std::regex block(R"(^[ \t]*(?:global[ \t]+)?(struct|enum)\b[ \t]*(\w*))");
    static const std::regex variable(
        R"(^[ \t]*(?!(?:global|const|return|untyped|function|struct|enum|else)\b)[A-Za-z_]\w*(?:[ \t]*<[^=()]*>)?[ \t]+(\w+)[ \t]*(?:=.*)?(?://.*)?$)");
    // The matching '}' of the first '{' at or after from (strings and comments skipped), or npos.
    auto close_of = [&](std::size_t from) -> std::size_t {
        const auto open = text.find('{', from);
        if (open == text.npos)
            return open;
        int d = 0;
        for (std::size_t i = open; i < text.size(); ++i)
        {
            char c = text[i];
            if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
                i = std::min(text.find('\n', i), text.size()) - 1;
            else if (c == '"')
                for (++i; i < text.size() && text[i] != '"'; i += text[i] == '\\' ? 2 : 1)
                    ;
            else if (c == '{')
                ++d;
            else if (c == '}' && --d == 0)
                return i;
        }
        return text.npos;
    };
    int depth = 0;
    for (std::size_t at = 0; at < text.size();)
    {
        auto eol = text.find('\n', at);
        if (eol == text.npos)
            eol = text.size();
        const std::string line = text.substr(at, eol - at);
        std::smatch m;
        if (depth == 0 && line.find("function") != line.npos && std::regex_search(line, m, head) &&
            line.find("global") == line.npos)
        {
            const auto i = close_of(at);
            if (i == text.npos)
                return std::nullopt;
            functions.emplace(m[1], Span{at, i + 1});
            at = text.find('\n', i);
            at = at == text.npos ? text.size() : at + 1;
            continue;
        }
        if (depth == 0 && line.find("const") != line.npos && std::regex_search(line, m, constant))
            constants.emplace(m[1], Span{at, eol});
        else if (depth == 0 && std::regex_search(line, m, block))
        {
            const auto i = close_of(at);
            if (i == text.npos)
                return std::nullopt;
            auto end = std::min(text.find('\n', i), text.size());
            std::string name = m[2];
            if (name.empty()) // "struct { ... } name"
                each_token(std::string_view(text).substr(i, end - i), [&](std::string_view token, std::size_t, std::string_view) {
                    if (name.empty())
                        name = token;
                });
            if (!name.empty())
            {
                declarations.emplace(name, Span{at, end});
                blocks.insert(name);
            }
            at = end + 1;
            continue;
        }
        else if (depth == 0 && std::regex_search(line, m, variable))
        {
            auto end = eol;
            if (std::count(line.begin(), line.end(), '{') > std::count(line.begin(), line.end(), '}'))
            {
                const auto i = close_of(at);
                if (i == text.npos)
                    return std::nullopt;
                end = std::min(text.find('\n', i), text.size());
            }
            declarations.emplace(m[1], Span{at, end});
            at = end + 1;
            continue;
        }
        for (char c : line.substr(0, line.find("//")))
            depth += c == '{' ? 1 : c == '}' ? -1 : 0;
        depth = std::max(depth, 0);
        at = eol + 1;
    }
    if (!functions.contains(root))
        return std::nullopt;
    std::set<std::string> used_functions, used_constants, used_declarations;
    // A struct field or enum member name inside its own body is not a reference to a file declaration.
    auto member = [](std::string_view body, std::size_t offset, const std::string &token, const std::string &owner) {
        if (token == owner)
            return false;
        auto i = offset;
        while (i && (body[i - 1] == ' ' || body[i - 1] == '\t'))
            --i;
        if (body.substr(0, offset).find('{') == body.npos)
            return false;
        const char before = i ? body[i - 1] : '\n';
        return before == '\n' || before == '{' || before == ',' || before == '>' || before == ')' ||
               ((std::isalnum(static_cast<unsigned char>(before)) || before == '_') && i != offset);
    };
    std::vector<std::string> work{root};
    Extracted out;
    while (!work.empty())
    {
        auto name = work.back();
        work.pop_back();
        Span span = functions.contains(name)    ? functions[name]
                    : constants.contains(name)  ? constants[name]
                                                : declarations[name];
        const bool in_block = blocks.contains(name);
        std::string_view body(text.data() + span.begin, span.end - span.begin);
        bool problem = false;
        each_token(body, [&](std::string_view token, std::size_t offset, std::string_view literal) {
            if (token.empty())
            {
                out.literals.emplace(literal);
                return;
            }
            std::string t(token);
            if (offset && body[offset - 1] == '.')
                return;
            if (in_block && member(body, offset, t, name))
            {
                // Field types are still references; only the member's own name is skipped.
                return;
            }
            if (functions.contains(t) && used_functions.insert(t).second)
                work.push_back(t);
            else if (constants.contains(t) && !functions.contains(t) && used_constants.insert(t).second)
                work.push_back(t);
            else if (declarations.contains(t) && !functions.contains(t) && !constants.contains(t))
            {
                if (used_declarations.insert(t).second)
                    work.push_back(t);
            }
            else if (!functions.contains(t) && !constants.contains(t) && catalog.level_only_globals.contains(t))
                problem = true;
            if (t == "CreateEntity")
            {
                auto q = body.find('"', offset), e = q == body.npos ? q : body.find('"', q + 1);
                if (e != body.npos && body.substr(offset, q - offset).find(')') == body.npos)
                    out.created.emplace(body.substr(q + 1, e - q - 1));
            }
        });
        if (problem)
            return std::nullopt;
    }
    used_functions.insert(root);
    const auto prefix = "ResourceShipped_" + stem_identifier(file) + "_";
    auto rename = [&](std::string_view part, const std::string &block_name) {
        std::string result;
        std::size_t last = 0;
        each_token(part, [&](std::string_view token, std::size_t offset, std::string_view) {
            if (token.empty())
                return;
            std::string t(token);
            if ((used_functions.contains(t) || used_constants.contains(t) || used_declarations.contains(t)) &&
                (offset == 0 || part[offset - 1] != '.') &&
                (block_name.empty() || !member(part, offset, t, block_name)))
            {
                result.append(part.substr(last, offset - last));
                result += prefix + t;
                last = offset + token.size();
            }
        });
        result.append(part.substr(last));
        return result;
    };
    auto add = [&](const Span &span, const std::string &block_name) {
        std::string copy = text.substr(span.begin, span.end - span.begin);
        static const std::regex exported(R"(^([ \t]*)global[ \t]+(?=const\b|struct\b|enum\b))");
        copy = std::regex_replace(copy, exported, "$1", std::regex_constants::format_first_only);
        out.pieces.emplace(std::pair{file, span.begin}, rename(copy, block_name));
    };
    for (const auto &c : used_constants)
        add(constants[c], {});
    for (const auto &d : used_declarations)
        add(declarations[d], blocks.contains(d) ? d : std::string());
    for (const auto &fn : used_functions)
        add(functions[fn], {});
    // Precache calls the source file makes for assets the copy uses (by constant or literal).
    static const std::regex precache(R"re((Precache\w*)\(\s*(\$?"([^"]+)"|\w+)\s*\))re");
    std::set<std::string> seen_precache;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), precache); it != std::sregex_iterator(); ++it)
    {
        const auto arg = (*it)[2].str();
        const bool used = (*it)[3].matched ? out.literals.contains((*it)[3].str()) : used_constants.contains(arg);
        if (used && seen_precache.insert(it->str()).second)
            out.precache.push_back(rename(it->str(), {}));
    }
    out.root = prefix + root;
    return out;
}
}

namespace
{
#include "foundation/map_scripts_doors.inl"
#include "foundation/map_scripts_spawners.inl"
#include "foundation/map_scripts_npc.inl"
#include "foundation/map_scripts_bins.inl"
#include "foundation/map_scripts_lift.inl"
#include "foundation/map_scripts_lab.inl"
#include "foundation/map_scripts_animated.inl"
#include "foundation/map_scripts_music.inl"
#include "foundation/map_scripts_hovertank.inl"
#include "foundation/map_scripts_deploy.inl"
#include "foundation/map_scripts_npcnav.inl"
#include "foundation/map_scripts_npczip.inl"
#include "foundation/map_scripts_paths.inl"
#include "foundation/map_scripts_camera.inl"
}
#include "foundation/map_scripts_names.inl"

// ---- Compile ------------------------------------------------------------------------------------------------
#include "foundation/map_world_rui_script.inl"
#include "foundation/map_vgui_script.inl"
#include "foundation/map_volume_script.inl"
#include "foundation/map_trigger_script.inl"
std::optional<SceneScript> scene_script(const MapScript &s)
{
    // The exporter's contract (modules/ReDirect/scripts/universal_redirect.py): "global function RutSeq_<name>_Init".
    constexpr std::string_view declared = "global function RutSeq_", ending = "_Init";
    SceneScript out;
    if (!has_server(s.realm))
        return {};
    for (std::size_t at = 0; out.init.empty() && (at = s.text.find(declared, at)) != std::string::npos;)
    {
        at += std::string_view("global function ").size();
        auto end = at;
        while (end < s.text.size() && identifier(std::string_view(s.text).substr(at, end + 1 - at)))
            ++end;
        if (const auto name = s.text.substr(at, end - at); name.ends_with(ending))
            out.init = name;
    }
    if (out.init.empty())
        return {};
    const auto each = [&](std::string_view call, std::vector<std::string> &to) {
        for (std::size_t at = 0; (at = s.text.find(call, at)) != std::string::npos;)
        {
            at += call.size();
            const auto end = s.text.find('"', at);
            if (end == std::string::npos)
                break;
            if (auto text = s.text.substr(at, end - at); std::find(to.begin(), to.end(), text) == to.end())
                to.push_back(std::move(text));
        }
    };
    each("GetEntArrayByScriptName( \"", out.anchors);
    each("PrecacheModel( $\"", out.models);
    // The line universal_redirect_managed.py writes for a scene with a loop.
    constexpr std::string_view repeats = "\n// Repeat {";
    if (const auto at = s.text.find(repeats); at != std::string::npos)
    {
        const auto from = at + repeats.size() - 1;
        rapidjson::Document row;
        row.Parse(s.text.data() + from, std::min(s.text.find('\n', from), s.text.size()) - from);
        if (row.HasParseError() || !row.IsObject())
            fail("The scene script \"" + display_name(s) + "\" has a damaged Repeat line. Export the scene again in ReDirect.");
        DeployNode node{std::string(rb_profile::text(row, "title")), std::string(rb_profile::text(row, "trigger")),
                        rb_profile::real(row, "gap", 0), deploy_button_place()};
        out.repeat = std::move(node);
    }
    return out;
}
std::vector<std::pair<std::string, std::string>> deploy_triggers()
{
    std::vector<std::pair<std::string, std::string>> out;
    if (const auto *rows = rb_profile::member(deploy_profile(), "triggers"); rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
            out.emplace_back(rb_profile::text(row, "value"), rb_profile::text(row, "label"));
    return out;
}
std::optional<DeployNode> deploy_node(const Document &document, const Entity &e)
{
    if (const auto kind = e.property(scripted_prop_key); !kind.empty())
        return deploy_prop(kind);
    const auto name = e.property("script_name");
    if (name.empty())
        return {};
    for (const auto &s : document.scripts)
    {
        if (s.text.find("GetEntArrayByScriptName( \"" + name + "\"") == std::string::npos)
            continue;
        auto now = s;
        if (auto text = current_export(s); !text.empty())
            now.text = std::move(text);
        if (const auto scene = scene_script(now);
            scene && scene->repeat && std::find(scene->anchors.begin(), scene->anchors.end(), name) != scene->anchors.end())
            return scene->repeat;
    }
    return {};
}
std::optional<Document> with_current_exports(const Document &document,
                                             std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    std::optional<Document> out;
    for (std::size_t i = 0; i < document.scripts.size(); ++i)
        if (auto text = current_export(document.scripts[i]); !text.empty() && text != document.scripts[i].text)
        {
            if (!out)
                out = document;
            out->scripts[i].text = std::move(text);
            if (warnings)
                warnings->push_back({ObjectId{}, "The scene script \"" + display_name(document.scripts[i]) + "\" is an "
                                                 "earlier export that starts by itself. The map uses the current one."});
        }
    return out;
}
std::vector<File> compile(const Document &document, std::string_view map, const Catalog *catalog,
                          std::vector<std::pair<ObjectId, std::string>> *warnings)
{
    if (auto needs = map_requirements_entity(document))
    {
        auto labelled = document;
        for (auto &e : labelled.entities)
            if (!e.property(requirements_key).empty())
                e.set_property(std::string(requirements_key), {});
        labelled.entities.push_back(std::move(*needs));
        return compile(labelled, map, catalog, warnings);
    }
    if (const auto renewed = with_current_exports(document, warnings))
        return compile(*renewed, map, catalog, warnings);
    if (const auto packed = with_packed_models(document))
        return compile(*packed, map, catalog, warnings);
    std::string why;
    if (!validate(document.scripts, why))
        fail(why);
    struct Bound
    {
        std::string kind, classname, editorclass, value, server, client;
        bool operator<(const Bound &o) const
        {
            return std::tie(kind, classname, editorclass, value, server, client) <
                   std::tie(o.kind, o.classname, o.editorclass, o.value, o.server, o.client);
        }
    };
    std::set<Bound> bound;
    std::set<std::string> server_models, client_models;
    std::vector<std::string> world_ruis;
    std::string world_rui_functions, world_rui_labels;
    std::size_t world_rui_index = 0;
    bool world_rui_use = false;
    // Level-only shipped companions: file -> realm, and their init functions per realm.
    std::map<std::string, std::string> companions;
    std::set<std::string> server_inits, client_inits, handled_keys;
    // Copied shipped handlers: realm -> code, and realm -> registration/startup lines.
    std::map<std::string, std::string> shipped_code, shipped_start;
    // Shipped copies: (source file, offset) -> the realms that need the piece, and its code.
    std::map<std::pair<std::string, std::size_t>, std::pair<std::set<std::string>, std::string>> copied_pieces;
    std::set<std::string> extracted_roots;
    auto registration = [](const Binding &b, const std::string &fn) -> std::string {
        const auto api = b.api;
        if (api == "AddSpawnCallback_ScriptName")
            return api + "( " + squirrel_string(b.value) + ", " + fn + " )";
        if (api == "AddSpawnCallbackEditorClass")
            return api + "( " + squirrel_string(b.classname) + ", " + squirrel_string(b.editorclass) + ", " + fn + " )";
        if (api == "AddSpawnCallback" || api == "AddCreateCallback")
            return api + "( " + squirrel_string(b.classname) + ", " + fn + " )";
        return {};
    };
    std::function<bool(const Binding &)> extract_binding = [&](const Binding &b) -> bool {
        const bool lookup = b.handler.empty();
        const auto root = lookup ? b.function : b.handler;
        if (!extracted_roots.insert(b.file + '\n' + root + '\n' + b.realm).second)
            return true;
        auto copy = extract_shipped(*catalog, b.file, root);
        if (!copy)
            return false;
        std::string start;
        if (lookup)
        {
            // Lookups run once entities exist, like the shipped EntitiesDidLoad callers.
            const std::regex zero("function\\s+" + copy->root + "\\s*\\(\\s*\\)");
            if (std::none_of(copy->pieces.begin(), copy->pieces.end(),
                             [&](const auto &piece) { return std::regex_search(piece.second, zero); }))
                return false;
            start = "AddCallback_EntitiesDidLoad( " + copy->root + " )";
        }
        else if ((start = registration(b, copy->root)).empty())
            return false;
        for (const auto &[at, code] : copy->pieces)
        {
            auto &piece = copied_pieces[at];
            piece.second = code;
            for (const auto *side : {"SERVER", "CLIENT", "UI"})
                if (b.realm.find(side) != b.realm.npos)
                    piece.first.insert(side);
        }
        for (const auto &line : copy->precache)
            shipped_start[b.realm] += "    " + line + "\n";
        shipped_start[b.realm] += "    " + start + "\n";
        // Entities the copy creates at runtime: their client/server handlers from the same shipped map set, linked by
        // a string the copy also uses (e.g. the targetname it gives them).
        for (const auto &created : copy->created)
            for (const auto &other : catalog->bindings)
            {
                if (other.kind != "classname" || other.classname != created || other.handler.empty() ||
                    other.file == b.file || other.base)
                    continue;
                bool shared_map = false;
                for (const auto &[m1, r1] : other.levels)
                    for (const auto &[m2, r2] : b.levels)
                        shared_map |= m1 == m2;
                if (!shared_map)
                    continue;
                auto peer = extract_shipped(*catalog, other.file, other.handler);
                if (!peer)
                    continue;
                bool linked = false;
                for (const auto &literal : peer->literals)
                    linked |= literal.size() > 1 && literal != created && copy->literals.contains(literal);
                if (linked)
                    extract_binding(other);
            }
        return true;
    };
    // Makes a shipped file serve its entity key on this map; false when its init cannot be called here.
    std::vector<const Binding *> started;
    auto start_binding = [&](const Binding &b) -> bool {
        if (b.base && (b.init_global || b.init.empty()))
            return true; // the game runs it on every map
        // A base file's lookup belongs to whatever feature its init sets up, not to the entity.
        if (b.init.empty() || !b.init_blocked.empty() || (b.base && b.handler.empty()))
            return false;
        bool call = true;
        std::vector<const Binding *> replaced;
        for (const auto *other : started)
        {
            if (other->init_runs.contains(b.init))
                call = false; // already run, directly or through the other init
            else if (b.init_runs.contains(other->init))
                replaced.push_back(other);
            else if (std::any_of(b.init_runs.begin(), b.init_runs.end(),
                                 [&](const std::string &f) { return other->init_runs.contains(f); }))
                return false;
        }
        if (!b.base)
            companions.emplace(b.file, b.levels.front().second);
        if (!call)
            return true;
        for (const auto *other : replaced)
        {
            server_inits.erase(other->init);
            client_inits.erase(other->init);
            std::erase(started, other);
        }
        started.push_back(&b);
        if (has_server(b.init_realm))
            server_inits.insert(b.init);
        if (has_client(b.init_realm))
            client_inits.insert(b.init);
        return true;
    };
    if (auto v = vault_script(document); !v.code.empty())
    {
        shipped_code["SERVER"] += v.code;
        shipped_start["SERVER"] += v.start;
    }
    for (const auto &e : document.entities)
    {
        const auto label = "Entity " + std::to_string(e.id) + " (" + e.property("classname") + ")";
        const auto server = e.property(server_callback_key), client = e.property(client_callback_key);
        const auto attached = e.property(script_key);
        if (!attached.empty() || !server.empty() || !client.empty())
        {
            if (!attached.empty() && !find_script(document.scripts, attached))
                fail(label + " is attached to script \"" + attached + "\", which the project does not contain");
            auto kind = e.property(bind_key);
            if (kind.empty())
                kind = "script_name";
            if (!kind_valid(kind))
                fail(label + " has an unsupported binding \"" + kind + "\"");
            for (const auto &fn : {server, client})
                if (!fn.empty() && !identifier(fn))
                    fail(label + " callback \"" + fn + "\" is not a Squirrel function name");
            Bound b{kind, e.property("classname"), {}, {}, server, client};
            if (b.classname.empty())
                fail(label + " has no classname");
            if (kind == "editorclass")
            {
                b.editorclass = e.property("editorclass");
                if (b.editorclass.empty())
                    fail(label + " is bound by editorclass but has none");
                if (!client.empty())
                    fail(label + ": shipped scripts bind editorclass on the server only; bind by script_name for a "
                                 "client callback");
            }
            else if (kind == "script_name" || kind == "targetname")
            {
                b.value = e.property(kind);
                if (b.value.empty())
                    fail(label + " is bound by " + kind + " but has none");
            }
            bound.insert(b);
            if (auto model = e.property("model"); !model.empty() && model.find('"') == model.npos)
            {
                if (!server.empty())
                    server_models.insert(model);
                if (!client.empty())
                    client_models.insert(model);
            }
        }
        if (catalog)
        {
            // Per specific binding key (classname alone matches every entity of a class, so it opts nothing in):
            // a handler loaded on every map, else a loadable level-only file, else a copy from a map's own script.
            std::map<std::string, std::vector<const Binding *>> keys;
            for (const auto *b : catalog->for_entity(e))
                if (b->kind != "classname")
                    keys[b->kind + '\n' + b->classname + '\n' + b->editorclass + '\n' + b->value].push_back(b);
            for (const auto &[key, list] : keys)
            {
                if (!handled_keys.insert(key).second)
                    continue;
                // What the game already runs comes first, then registered handlers, then lookups (code that merely
                // searches for the entity). An init is called only when nothing it runs has run or will run already.
                const auto rank = [](const Binding *b) {
                    return std::tuple(!(b->base && b->init_global), b->handler.empty(), !b->base);
                };
                std::vector<const Binding *> order;
                for (const auto *b : list)
                    if (b->base || (!b->levels.empty() && !b->map_entry))
                        order.push_back(b);
                std::stable_sort(order.begin(), order.end(),
                                 [&](const Binding *x, const Binding *y) { return rank(x) < rank(y); });
                if (std::any_of(order.begin(), order.end(), [&](const Binding *b) { return start_binding(*b); }))
                    continue;
                // A lookup in a file the game already loads is never copied: the copy would have its own state and
                // none of the setup that the loaded file does.
                for (const auto *b : list)
                    if (!(b->base && b->handler.empty()) && extract_binding(*b))
                        break;
            }
        }
        if (!e.property(world_rui_face_key).empty() && !e.property(world_rui_key).empty())
        {
            auto panel = world_rui_label_code(document, e, world_rui_index++, label);
            world_ruis.push_back(std::move(panel.start));
            world_rui_labels += panel.functions;
        }
        else if (extended_world_rui(e) && !e.property(world_rui_key).empty())
        {
            auto panel = world_rui_code(document, e, world_rui_index++, label);
            world_ruis.push_back(std::move(panel.start));
            world_rui_functions += panel.functions;
            world_rui_use |= panel.use;
        }
        else if (auto asset = e.property(world_rui_key); !asset.empty())
        {
            if (asset.find('"') != asset.npos || asset.find('\\') != asset.npos)
                fail(label + " world RUI asset \"" + asset + "\" is not an asset path");
            auto size = numbers(e.property(world_rui_size_key), 2, label + " world RUI size");
            if (size[0] <= 0 || size[1] <= 0)
                fail(label + " world RUI size must be positive");
            auto origin = numbers(e.property("origin").empty() ? "0 0 0" : e.property("origin"), 3, label + " origin");
            auto angles = numbers(e.property("angles").empty() ? "0 0 0" : e.property("angles"), 3, label + " angles");
            std::string code = "    {\n        vector ang = " + vector_literal(angles) +
                               "\n        float width = " + number(size[0]) + "\n        float height = " +
                               number(size[1]) + "\n        vector org = " + vector_literal(origin) +
                               " + AnglesToRight( ang ) * ( width * -0.5 ) + AnglesToUp( ang ) * ( height * 0.5 )\n"
                               "        var topo = RuiTopology_CreatePlane( org, AnglesToRight( ang ) * width, "
                               "AnglesToUp( ang ) * -height, true )\n        var rui = RuiCreate( $" +
                               squirrel_string(asset) + ", topo, RUI_DRAW_WORLD, 0 )\n";
            std::vector<std::pair<std::string, std::string>> args;
            for (const auto &[key, value] : e.properties)
                if (key.starts_with(world_rui_arg_prefix))
                    args.push_back({key.substr(world_rui_arg_prefix.size()), value});
            std::sort(args.begin(), args.end());
            for (const auto &[name, value] : args)
                code += "        " + rui_argument("rui", name, value, label) + "\n";
            code += "        file.worldRuis.append( rui )\n    }\n";
            world_ruis.push_back(std::move(code));
        }
    }
    volume_script_output(document, shipped_code, shipped_start);
    trigger_script_output(document, shipped_code, shipped_start, map, warnings);
    npc_missing_output(document, shipped_code, shipped_start);
    std::map<std::string, std::string> shipped_global;
    npc_script_output(document, shipped_global, shipped_code, shipped_start);
    bin_script_output(document, shipped_code, shipped_start);
    lower_bin_script_output(document, catalog, shipped_code, shipped_start);
    lift_script_output(document, shipped_code, shipped_start);
    lab_script_output(document, catalog, shipped_code, shipped_start);
    animated_script_output(document, shipped_code, shipped_start);
    std::vector<File> camera_files;
    vgui_script_output(document, shipped_code, shipped_start, camera_files, map, warnings);
    music_script_output(document, shipped_code, shipped_start);
    hovertank_script_output(document, catalog, shipped_code, shipped_start, copied_pieces, warnings);
    DeployOutput deploy;
    npcnav_script_output(document, shipped_code, shipped_start, deploy);
    npczip_script_output(document, shipped_code, shipped_start, warnings);
    path_script_output(document, shipped_code, shipped_start, warnings);
    camera_script_output(document, shipped_global, shipped_code, shipped_start, warnings);
    for (const auto &[name, code] : screen_overrides(document))
        shipped_start["CLIENT"] += "    {\n        ScreenOverrideInfo info\n" + code +
                                   "        ClApexScreens_AddScreenOverride( info )\n    }\n";
    std::size_t scene_drivers = 0;
    for (const auto &s : document.scripts)
    {
        const auto scene = scene_script(s);
        if (!scene)
            continue;
        const auto node = std::find_if(document.entities.begin(), document.entities.end(), [&](const Entity &e) {
            const auto name = e.property("script_name");
            return !name.empty() && std::find(scene->anchors.begin(), scene->anchors.end(), name) != scene->anchors.end();
        });
        if (node != document.entities.end() && scene->repeat &&
            (scene->repeat->trigger != "automatic" || deploy_keys_set(*node)))
        {
            const auto base = scene->init.substr(0, scene->init.size() - std::string_view("_Init").size());
            const auto driver = "ResourceDeploy_Scene" + std::to_string(scene_drivers++);
            deploy.code += "\nvoid function " + driver + "()\n{\n    " +
                           deploy_call(deploy, *node, *scene->repeat, base + "_Arrive") + "\n}\n";
            shipped_start["SERVER"] += "    " + base + "_SetDriver( " + driver + " )\n";
        }
        else if (node != document.entities.end() && !scene->repeat && deploy_keys_set(*node) && warnings)
            warnings->push_back({node->id, "The scene script \"" + display_name(s) + "\" does not repeat or is an earlier "
                                           "export, so its start and delay settings do nothing. Fix: turn on Repeat in "
                                           "ReDirect, export the scene again and attach it."});
        // A script of the user's may set the scene up itself; the scene's own file always names the function.
        if (std::none_of(document.scripts.begin(), document.scripts.end(), [&](const MapScript &other) {
                return &other != &s && other.text.find(scene->init + "(") != std::string::npos;
            }))
            server_inits.insert(scene->init);
        for (const auto &anchor : scene->anchors)
            if (warnings && std::none_of(document.entities.begin(), document.entities.end(), [&](const Entity &e) {
                    return e.property("script_name") == anchor;
                }))
                warnings->push_back({ObjectId{}, "The scene script \"" + display_name(s) + "\" plays at the entity with "
                                                 "script_name \"" + anchor + "\", which is not in this map, so the "
                                                 "scene does not run. Fix: place an info_target with that script_name."});
    }
    if (deploy.used)
    {
        shipped_code["SERVER"] += std::string(deploy_runtime) + deploy.code;
        server_models.insert(deploy.models.begin(), deploy.models.end());
        for (const auto &e : deploy.panels)
        {
            auto panel = world_rui_code(document, e, world_rui_index++, "Button of entity " + std::to_string(e.id));
            world_ruis.push_back(std::move(panel.start));
            world_rui_functions += panel.functions;
        }
    }
    if (warnings && catalog)
        check_nested_rui_sizes(document, *warnings);
    auto names = map_names(document);
    for (const auto *code : {&shipped_code, &shipped_start})
        for (const auto &[realm, text] : *code)
            names.add_script(realm, text);
    if (document.scripts.empty() && bound.empty() && companions.empty() && world_ruis.empty() && names.empty() &&
        shipped_start.empty() && server_inits.empty() && client_inits.empty())
        return {};

    const std::string name(map);
    auto defines = [&](std::string_view callback, bool server) {
        for (const auto &s : document.scripts)
            if ((server ? has_server(s.realm) : has_client(s.realm)) &&
                s.text.find("function " + std::string(callback)) != std::string::npos)
                return true;
        return false;
    };
    const bool user_server_init = defines("CodeCallback_MapInit", true),
               user_client_init = defines("ClientCodeCallback_MapInit", false);
    auto calls_generated = [&](std::string_view init) {
        for (const auto &s : document.scripts)
            if (s.text.find(std::string(init) + "(") != std::string::npos)
                return true;
        return false;
    };
    if (user_server_init && !calls_generated("ResourceMap_ServerInit"))
        fail("The server CodeCallback_MapInit must call ResourceMap_ServerInit() so entity bindings and companion "
             "scripts initialize");
    if (user_client_init && !calls_generated("ResourceMap_ClientInit"))
        fail("The client ClientCodeCallback_MapInit must call ResourceMap_ClientInit() so entity bindings, world "
             "RUIs and companion scripts initialize");

    std::string g = "// Generated by ReBuild from the map project; edit the project, not this file.\n"
                    "// Loaded only on " + name + " through scripts/levels/" + name + ".rson.\n\n"
                    "global function ResourceMap_ServerInit\nglobal function ResourceMap_ClientInit\n";
    // Squirrel refuses a global declaration after the file's first function, so every one is emitted up here.
    if (!user_server_init)
        g += "#if SERVER\nglobal function CodeCallback_MapInit\n#endif\n";
    if (!user_client_init)
        g += "#if CLIENT\nglobal function ClientCodeCallback_MapInit\n#endif\n";
    for (const auto &[realm, declared] : shipped_global)
        g += "#if " + realm + "\n" + declared + "#endif\n";
    g += "\n"
                    "struct\n{\n    array<var> worldRuis\n" +
         std::string(world_rui_use ? "    int worldRuiUses\n" : "") + "} file\n\n";
    std::string copied_from, guard;
    for (const auto &[at, piece] : copied_pieces)
    {
        std::string realm;
        if (!(piece.first.contains("SERVER") && piece.first.contains("CLIENT")))
            for (const auto &side : piece.first)
                realm += (realm.empty() ? "" : " || ") + side;
        if (!guard.empty() && (realm != guard || at.first != copied_from))
            g += "#endif\n", guard.clear();
        if (at.first != copied_from)
            g += "// Copied from shipped " + (copied_from = at.first) + " (its map's own level script) by ReBuild.\n";
        if (!realm.empty() && guard.empty())
            g += "#if " + (guard = realm) + "\n";
        g += piece.second + "\n";
    }
    if (!guard.empty())
        g += "#endif\n";
    for (const auto &[realm, code] : shipped_code)
        g += realm == "SERVER || CLIENT" ? code : "#if " + realm + "\n" + code + "#endif\n";
    if (!names.server.signals.empty() || !names.client.signals.empty())
        g += register_signal_code();
    g += "#if SERVER\n";
    if (!user_server_init)
        g += "void function CodeCallback_MapInit()\n{\n    "
             "ResourceMap_ServerInit()\n}\n\n";
    g += "void function ResourceMap_ServerInit()\n{\n" + signal_lines(names.server);
    for (const auto &[realm, start] : shipped_start)
        if (has_server(realm))
            g += start;
    for (const auto &m : server_models)
        g += "    PrecacheModel( $" + squirrel_string(m) + " )\n";
    for (const auto &init : server_inits)
        g += "    " + init + "()\n";
    for (const auto &b : bound)
    {
        if (b.server.empty())
            continue;
        if (b.kind == "script_name")
            g += "    AddSpawnCallback_ScriptName( " + squirrel_string(b.value) + ", " + b.server + " )\n";
        else if (b.kind == "editorclass")
            g += "    AddSpawnCallbackEditorClass( " + squirrel_string(b.classname) + ", " + squirrel_string(b.editorclass) + ", " +
                 b.server + " )\n";
        else if (b.kind == "classname")
            g += "    AddSpawnCallback( " + squirrel_string(b.classname) + ", " + b.server + " )\n";
        else
        {
            const auto each = [&](const char *find, const std::string &value) {
                g += std::string("    AddCallback_EntitiesDidLoad( void function() {\n        foreach ( entity ent : ") +
                     find + "( " + squirrel_string(value) + " ) )\n            " + b.server + "( ent )\n    } )\n";
            };
            each("GetEntArrayByName_Expensive", b.value);
            // A spawner carries no targetname in game (its spawned entity does); it is found by script_name.
            std::set<std::string> spawners;
            for (const auto &e : document.entities)
                if (entity_output::authored_spawner(e) && e.property("targetname") == b.value)
                    spawners.insert(entity_output::spawner_lookup(e));
            for (const auto &lookup : spawners)
                each("GetEntArrayByScriptName", lookup);
        }
    }
    g += flag_lines(names.server, names.server_own);
    g += "}\n#else\nvoid function ResourceMap_ServerInit()\n{\n}\n#endif\n\n#if CLIENT\n";
    if (!user_client_init)
        g += "void function ClientCodeCallback_MapInit()\n{\n    "
             "ResourceMap_ClientInit()\n}\n\n";
    std::map<std::string, std::vector<const Bound *>> by_class;
    for (const auto &b : bound)
        if (!b.client.empty() && b.kind != "targetname")
            by_class[b.classname].push_back(&b);
    g += "void function ResourceMap_ClientInit()\n{\n" + signal_lines(names.client);
    for (const auto &[realm, start] : shipped_start)
        if (has_client(realm))
            g += start;
    for (const auto &m : client_models)
        g += "    PrecacheModel( $" + squirrel_string(m) + " )\n";
    for (const auto &init : client_inits)
        g += "    " + init + "()\n";
    std::size_t index = 0;
    for (const auto &[classname, list] : by_class)
        g += "    AddCreateCallback( " + squirrel_string(classname) + ", ResourceMap_ClientCreated" + std::to_string(index++) +
             " )\n";
    for (const auto &b : bound)
        if (!b.client.empty() && b.kind == "targetname")
            g += "    AddCallback_EntitiesDidLoad( void function() {\n        foreach ( entity ent : "
                 "GetEntArrayByName_Expensive( " + squirrel_string(b.value) + " ) )\n            " + b.client +
                 "( ent )\n    } )\n";
    if (!world_ruis.empty())
        g += "    AddCallback_EntitiesDidLoad( ResourceMap_CreateWorldRuis )\n";
    if (world_rui_use)
        g += "    RegisterConCommandTriggeredCallback( \"+use\", ResourceMap_WorldRuiUse )\n"
             "    RegisterConCommandTriggeredCallback( \"+useAndReload\", ResourceMap_WorldRuiUse )\n";
    g += flag_lines(names.client, names.client_own);
    g += "}\n";
    index = 0;
    for (const auto &[classname, list] : by_class)
    {
        g += "\nvoid function ResourceMap_ClientCreated" + std::to_string(index++) + "( entity ent )\n{\n";
        bool any_name = false;
        for (const auto *b : list)
            if (b->kind == "script_name")
            {
                g += "    if ( ent.GetScriptName() == " + squirrel_string(b->value) + " )\n        " + b->client + "( ent )\n";
                any_name = true;
            }
            else
                g += "    " + b->client + "( ent )\n";
        (void)any_name;
        g += "}\n";
    }
    if (!world_ruis.empty())
    {
        g += "\nvoid function ResourceMap_CreateWorldRuis()\n{\n";
        for (const auto &code : world_ruis)
            g += code;
        g += "}\n";
        if (world_rui_use)
            g += "\nvoid function ResourceMap_WorldRuiUse( entity player )\n{\n    file.worldRuiUses++\n}\n";
        if (!world_rui_functions.empty())
            g += std::string(world_rui_helpers) + world_rui_functions;
        if (!world_rui_labels.empty())
            g += std::string(world_rui_label_runtime) + world_rui_labels;
    }
    g += "#else\nvoid function ResourceMap_ClientInit()\n{\n}\n#endif\n";

    std::vector<File> out;
    std::map<std::string, std::vector<std::string>> lists; // realm -> vscripts paths
    const auto generated = "mp/levels/" + name + "_resource.gnut";
    for (const auto &[file, realm] : companions)
        lists[realm].push_back(file);
    lists["SERVER || CLIENT"].push_back(generated);
    for (const auto &s : document.scripts)
    {
        const auto path = compiled_path(s, map);
        lists[s.realm].push_back(path);
        out.push_back({"scripts/vscripts/" + path, s.text});
    }
    out.push_back({"scripts/vscripts/" + generated, std::move(g)});
    std::string rson = "// Generated by ReBuild: this map's script list (shipped layout platform/scripts/levels).\n";
    // The generated script comes first: a type it declares must be known when a script of the map has a field of it.
    std::vector<std::string_view> order(std::begin(realms), std::end(realms));
    std::stable_partition(order.begin(), order.end(), [](std::string_view realm) { return realm == "SERVER || CLIENT"; });
    for (auto realm : order)
        if (auto it = lists.find(std::string(realm)); it != lists.end())
        {
            rson += "\nWhen: \"" + std::string(realm) + "\"\nScripts:\n[\n";
            for (const auto &path : it->second)
                rson += "\t" + path + "\n";
            rson += "]\n";
        }
    out.push_back({"scripts/levels/" + name + ".rson", std::move(rson)});
    std::move(camera_files.begin(), camera_files.end(), std::back_inserter(out));
    std::sort(out.begin(), out.end(), [](const File &a, const File &b) { return a.path < b.path; });
    return out;
}
std::string label_start(const Entity &label)
{
    return label_start(label, "Entity " + std::to_string(label.id));
}
Document packaged_project(const Document &document)
{
    auto out = document;
    const auto titles = volume_titles(document);
    for (auto &e : out.entities)
        if (const auto title = titles.find(e.id); title != titles.end())
            e.set_property(std::string(volume_title_key), title->second);
    out.annotations.clear();
    return out;
}
std::vector<File> compile(const Document &document, std::string_view map)
{
    auto catalog = shipped_catalog();
    return compile(document, map, catalog.get());
}

void test_scene_scripts()
{
    const auto check = [](bool ok, const char *what) {
        if (!ok)
            fail(std::string("scene scripts: ") + what);
    };
    const auto starts = [](const Document &d, std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr) {
        for (const auto &file : compile(d, "mp_scene_test", nullptr, warnings))
            if (file.path.ends_with("_resource.gnut"))
                return file.text.find("    RutSeq_test_Init()\n") != std::string::npos;
        return false;
    };
    Document d;
    Entity world;
    world.id = d.next_id++;
    world.set_property("classname", "worldspawn");
    d.entities.push_back(world);
    d.scripts.push_back({"test.nut", "SERVER",
                         "global function RutSeq_test_Play\nglobal function RutSeq_test_Init\n"
                         "void function RutSeq_test_Init()\n{\n\tPrecacheModel( $\"mdl/a/b.rmdl\" )\n"
                         "\tarray<entity> anchors = GetEntArrayByScriptName( \"stage\" )\n}\n",
                         false});
    const auto scene = scene_script(d.scripts.front());
    check(scene && scene->init == "RutSeq_test_Init" && scene->models == std::vector<std::string>{"mdl/a/b.rmdl"} &&
              scene->anchors == std::vector<std::string>{"stage"},
          "a scene script is not read");
    std::vector<std::pair<ObjectId, std::string>> warnings;
    check(starts(d, &warnings), "an attached scene is not started by the map");
    check(warnings.size() == 1, "a missing anchor is not reported");
    Entity anchor;
    anchor.id = d.next_id++;
    anchor.set_property("classname", "info_target");
    anchor.set_property("origin", "0 0 0");
    anchor.set_property("script_name", "stage");
    d.entities.push_back(anchor);
    warnings.clear();
    check(starts(d, &warnings) && warnings.empty(), "an anchor in the map is reported as missing");
    d.scripts.push_back({"mine.nut", "SERVER", "void function Mine()\n{\n\tRutSeq_test_Init()\n}\n", false});
    check(!starts(d), "a scene the user's script starts is started twice");
    check(!scene_script(d.scripts.back()), "another script is taken for a scene");

    // Arrivals: who starts them, and when the next can come.
    const auto generated = [](const Document &doc, std::vector<std::pair<ObjectId, std::string>> *said = nullptr) {
        for (const auto &file : compile(doc, "mp_scene_test", nullptr, said))
            if (file.path.ends_with("_resource.gnut"))
                return file.text;
        return std::string();
    };
    const auto has = [](const std::string &text, std::string_view part) { return text.find(part) != text.npos; };
    d.scripts.pop_back();
    d.entities.back().set_property(std::string(deploy_delay_key), "8");
    warnings.clear();
    check(!has(generated(d, &warnings), "ResourceDeploy_") && warnings.size() == 1,
          "a scene that takes no driver is not reported");
    d.entities.back().set_property(std::string(deploy_delay_key), {});
    const auto plain = d.scripts.front().text;
    const auto repeating = [&](const char *trigger) {
        d.scripts.front().text = "// Head\n// Repeat {\"title\": \"Test \\\"1\\\"\", \"trigger\": \"" + std::string(trigger) +
                                 "\", \"gap\": 7.5}\n" + plain;
    };
    repeating("automatic");
    check(!has(generated(d), "ResourceDeploy_"), "a scene that repeats by itself is changed without a setting");
    d.entities.back().set_property(std::string(deploy_delay_key), "8");
    auto text = generated(d);
    check(has(text, "ResourceDeploy_Repeat( RutSeq_test_Arrive, 8.0 )") &&
              has(text, "RutSeq_test_SetDriver( ResourceDeploy_Scene0 )") && !has(text, "RuiCreate("),
          "the delay of a scene is not used");
    d.entities.back().set_property(std::string(deploy_delay_key), {});
    repeating("button");
    text = generated(d);
    check(has(text, "ResourceDeploy_Button( RutSeq_test_Arrive, 7.5, ") && has(text, "RuiCreate(") &&
              has(text, "\"titleText\", \"Test \\\"1\\\"\"") && !has(text, "    ResourceDeploy_Repeat( RutSeq"),
          "a scene started by a button has no button with a panel");
    check(text.find("_SetDriver( ") < text.find("    RutSeq_test_Init()\n"), "a scene is set up before its driver");
    d.entities.back().set_property(std::string(deploy_trigger_key), "automatic");
    check(has(generated(d), "ResourceDeploy_Repeat( RutSeq_test_Arrive, 7.5 )"), "automatic cannot be chosen");
    const auto refused = [&](std::string_view key, const char *value) {
        auto wrong = d;
        wrong.entities.back().set_property(std::string(key), value);
        try
        {
            generated(wrong);
        }
        catch (const std::exception &)
        {
            return true;
        }
        return false;
    };
    check(refused(deploy_delay_key, "-1") && refused(deploy_trigger_key, "sometimes"), "a wrong deploy key is accepted");
    d.scripts.clear();
    d.entities.back().set_property(std::string(deploy_trigger_key), {});
    d.entities.back().set_property(std::string(scripted_prop_key), "dropship");
    text = generated(d);
    check(has(text, "ResourceDeploy_Button( ResourceProp_Arrive0, ") && has(text, "RuiCreate("),
          "a scripted dropship has no button");
}
void test_map_scripts()
{
    test_scene_scripts();
    test_camera_scripts();
    test_script_names();
    Document d;
    Entity world;
    world.id = 1;
    world.set_property("classname", "worldspawn");
    Entity prop;
    prop.id = 2;
    prop.set_property("classname", "prop_script");
    prop.set_property("script_name", "door_a");
    prop.set_property("model", "mdl/test/door.rmdl");
    prop.set_property(std::string(script_key), "door.gnut");
    prop.set_property(std::string(server_callback_key), "Door_OnServerSpawned");
    prop.set_property(std::string(client_callback_key), "Door_OnClientCreated");
    Entity screen;
    screen.id = 3;
    screen.set_property("classname", "info_target");
    screen.set_property("origin", "10 20 30");
    screen.set_property(std::string(world_rui_key), "ui/info_debug_text.rpak");
    screen.set_property(std::string(world_rui_size_key), "128 64");
    screen.set_property(std::string(world_rui_arg_prefix) + "mainText", "string:Hello \"map\"");
    d.entities = {world, prop, screen};
    d.scripts.push_back(level_template("SERVER"));
    d.scripts.push_back({"door.gnut", "SERVER || CLIENT", "// door\n", false});
    auto files = compile(d, "mp_test", nullptr);
    auto find = [&](std::string_view p) -> const File & {
        for (const auto &f : files)
            if (f.path == p)
                return f;
        fail("map scripts test: missing " + std::string(p));
    };
    const auto &rson = find("scripts/levels/mp_test.rson");
    const auto &gen = find("scripts/vscripts/mp/levels/mp_test_resource.gnut");
    find("scripts/vscripts/mp/levels/mp_test.nut");
    find("scripts/vscripts/mp/levels/mp_test/door.gnut");
    auto need = [](bool ok, const char *why) {
        if (!ok)
            fail(std::string("map scripts test: ") + why);
    };
    need(rson.text.find("When: \"SERVER\"\nScripts:\n[\n\tmp/levels/mp_test.nut\n]") != std::string::npos,
         "server level script listed");
    need(rson.text.find("mp/levels/mp_test_resource.gnut") < rson.text.find("mp/levels/mp_test.nut"),
         "the generated script loads before the map's own scripts");
    need(rson.text.find("\tmp/levels/mp_test/door.gnut\n") != std::string::npos, "entity script listed");
    need(gen.text.find("AddSpawnCallback_ScriptName( \"door_a\", Door_OnServerSpawned )") != std::string::npos,
         "server binding");
    need(gen.text.find("ent.GetScriptName() == \"door_a\"") != std::string::npos, "client binding");
    need(gen.text.find("global function CodeCallback_MapInit") == std::string::npos, "user owns server map init");
    need(gen.text.find("global function ClientCodeCallback_MapInit") != std::string::npos, "generated client init");
    need(rewire::check_structure(gen.text, gen.path).empty(), "generated level script passes the structure check");
    need(gen.text.find("RuiCreate( $\"ui/info_debug_text.rpak\"") != std::string::npos, "world RUI");
    need(gen.text.find("\"Hello \\\"map\\\"\"") != std::string::npos, "escaped RUI string");
    need(compile(d, "mp_test", nullptr)[0].text == files[0].text, "deterministic");
    {
        // World RUI shapes, motion, parents, nesting and interaction; a plain panel keeps the plain plane block.
        const auto script = [&](std::vector<std::pair<std::string, std::string>> keys) {
            Document panels;
            Entity holder, panel = screen;
            holder.id = 2;
            holder.set_property("classname", "prop_dynamic");
            holder.set_property("script_name", "holder");
            holder.set_property("origin", "10 20 0");
            for (const auto &[key, value] : keys)
                panel.set_property("_resource_world_rui" + key, value);
            panels.entities = {world, holder, panel};
            for (const auto &f : compile(panels, "mp_test", nullptr))
                if (f.path.ends_with("_resource.gnut"))
                {
                    need(rewire::check_structure(f.text, f.path).empty(), "world RUI script structure");
                    return f.text;
                }
            return std::string();
        };
        const auto has = [&](const std::string &text, std::string_view part) {
            need(text.find(part) != text.npos, std::string(part).c_str());
        };
        const auto plain = script({});
        has(plain, "        vector org = <10.0, 20.0, 30.0> + AnglesToRight( ang ) * ( width * -0.5 ) + AnglesToUp( ang ) "
                   "* ( height * 0.5 )\n        var topo = RuiTopology_CreatePlane( org, AnglesToRight( ang ) * width, "
                   "AnglesToUp( ang ) * -height, true )\n");
        need(plain.find("thread") == plain.npos && plain.find("worldRuiUses") == plain.npos, "plain panel stays plain");
        const auto sphere = script({{"_topology", "sphere"}, {"_sphere", "256 60 30 4"}, {"_sphere_to", "90 45"},
                                    {"_sphere_time", "4"}});
        has(sphere, "RuiTopology_CreateSphere( org, right, down, 256.0, 60.0, 30.0, 4.0 )");
        has(sphere, "RuiTopology_UpdateSphereArcs( topo, 60.0 + 30.0 * blend, 30.0 + 15.0 * blend, 4.0 )");
        const auto held = script({{"_parent", "holder"}, {"_nest_instance", "ui/basic_image.rpak"},
                                  {"_nestarg_instance.basicImage", "image:white"}, {"_on", "use"}, {"_on_radius", "96"},
                                  {"_on_arg_mainText", "string:On"}, {"_resolution", "800 2400"}});
        has(held, "RuiTopology_SetParent( topo, parentEnt )");
        has(held, "RUI_DRAW_WORLD, 0 )\n    RuiSetResolution( rui, 800.0, 2400.0 )\n");
        need(nested_canvas_fits({1920, 1080}, {1920, 1080}) && !nested_canvas_fits({1920, 1080}, {800, 2400}) &&
                 !nested_canvas_fits({200, 100}, {201, 100}), "a nested RUI must fit the canvas of its host");
        has(held, "RuiCreateNested( rui, \"instance\", $\"ui/basic_image.rpak\" )");
        has(held, "RuiSetImage( nested0, \"basicImage\", $\"white\" )");
        has(held, "RegisterConCommandTriggeredCallback( \"+use\", ResourceMap_WorldRuiUse )");
        has(script({{"_topology", "vectors"}, {"_right", "0 64 0"}, {"_down", "16 0 -64"}, {"_spin", "0 45 0"}}),
            "RuiTopology_UpdatePos( topo, org, right, down )");
        for (const auto &bad : std::vector<std::vector<std::pair<std::string, std::string>>>{
                 {{"_topology", "cube"}}, {{"_parent", "nobody"}}, {{"_on", "near"}}, {{"_repeat", "2"}},
                 {{"_resolution", "800"}}, {{"_resolution", "0 2400"}},
                 {{"_topology", "vectors"}, {"_right", "0 1 0"}, {"_down", "0 2 0"}}})
        {
            bool refused = false;
            try
            {
                script(bad);
            }
            catch (const std::exception &)
            {
                refused = true;
            }
            need(refused, "world RUI keys that cannot work are refused");
        }
        Document screens;
        Entity tv;
        tv.id = 2;
        tv.set_property("classname", "prop_static");
        tv.set_property("script_name", "tv");
        tv.set_property(std::string(prop_rui_override_key), "ui/apex_screen.rpak");
        tv.set_property(std::string(prop_rui_override_arg_prefix) + "customLogoSize", "float3:10 10 0");
        screens.entities = {world, tv};
        std::string text;
        for (const auto &f : compile(screens, "mp_test", nullptr))
            text += f.text;
        has(text, "info.vars.float3s[ \"customLogoSize\" ] <- <10.0, 10.0, 0.0>");
        has(text, "ClApexScreens_AddScreenOverride( info )");
        need(text.find("ShApexScreens_Init") == text.npos, "the game's own screen init is not repeated");
    }
    {
        // VGUI screens and live cameras, against a game folder with 1 screen of every kind of element.
        struct GameFolder
        {
            std::filesystem::path root =
                std::filesystem::temp_directory_path() / ("rut-vgui-self-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
            GameFolder()
            {
                std::filesystem::create_directories(root / "platform" / "scripts" / "screens");
                std::ofstream(root / "platform" / "scripts" / "vgui_screens.txt")
                    << "VGUI_Screens\n{\n panel\n {\n pixelswide 400\n pixelshigh 200\n resfile "
                       "\"scripts/screens/panel.res\"\n }\n lost { pixelswide 1 pixelshigh 1 resfile \"none.res\" }\n}\n";
                std::ofstream(root / "platform" / "scripts" / "screens" / "panel.res")
                    << "panel.res\n{\n Background { ControlName ImagePanel wide 400 tall 200 scaleImage 1 image vgui/HUD/back }\n"
                       " Static { ControlName ImagePanel wide 400 tall 200 image vgui/HUD/static zpos 1000 }\n"
                       " State { ControlName Label xpos 10 ypos 0 wide 200 tall 50 labelText \"#STATE\" "
                       "pin_to_sibling Background pin_corner_to_sibling BOTTOM_RIGHT pin_to_sibling_corner CENTER }\n"
                       " Unset { ControlName Label wide 200 tall 50 labelText \"\" }\n Map { ControlName CMapOverview }\n}\n";
                const auto images = root / "platform" / "materials" / "vgui" / "hud";
                std::filesystem::create_directories(images);
                std::ofstream(images / "back.vmt") << "\"UnlitTwoTexture\"\n{\n\"$translucent\" 0\n\"Proxies\" { \"UniformNoise\" "
                                                      "{ \"resultVar\" \"$color\" } }\n}\n";
                for (const char id : {'0', '1'})
                    std::ofstream(images / (std::string("vdu_hud_cam") + id + ".vmt"))
                        << "\"UnlitTwoTexture\"\n{\n\"$Texture2\" \"_rt_Camera" << id
                        << "\"\n\"$translucent\" \"1\"\n\"$vertexalpha\" \"1\"\n\"$ignorez\"     \"1\"\n\"Proxies\" { }\n}\n";
                std::ofstream(images / "ring.vmt") << "\"Basic\" { \"$additive\" \"1\" }\n";
                std::ofstream(images / "blink.vmt") << "\"Basic\" { \"Proxies\" { \"UniformNoise\" { \"resultVar\" \"$alpha\" } } }\n";
                vgui_test_folder = root;
            }
            ~GameFolder()
            {
                vgui_test_folder.clear();
                std::error_code ignored;
                std::filesystem::remove_all(root, ignored);
            }
        } game_folder;
        std::map<std::string, std::string> materials; // of the last script
        const auto script = [&](std::vector<std::pair<std::string, std::string>> camera,
                                std::vector<std::pair<std::string, std::string>> screen_keys) {
            Document views;
            Entity eye, tv;
            eye.id = 2, tv.id = 3;
            for (auto *e : {&eye, &tv})
                e->set_property("classname", "info_target"), e->set_property("origin", "10 20 30");
            for (const auto &[key, value] : camera)
                eye.set_property("_resource_camera" + key, value);
            for (const auto &[key, value] : screen_keys)
                tv.set_property("_resource_vgui" + key, value);
            views.entities = {world, eye, tv};
            materials.clear();
            std::string out;
            for (const auto &f : compile(views, "mp_test", nullptr))
                if (f.path.ends_with("_resource.gnut"))
                {
                    need(rewire::check_structure(f.text, f.path).empty(), "VGUI script structure");
                    out = f.text;
                }
                else if (f.path.ends_with(".vmt"))
                    materials[f.path] = f.text;
            return out;
        };
        using Keys = std::vector<std::pair<std::string, std::string>>;
        const Keys eye{{"", "yard"}, {"_fov", "70"}, {"_pan", "0 60 0"}, {"_pan_time", "8"}};
        const Keys tv{{"", "panel"}, {"_size", "160 90"}, {"_set_Background.camera", "yard"},
                      {"_set_Background.width", "500"}};
        const auto with = [](Keys keys, const std::string &key, const std::string &value) {
            std::erase_if(keys, [&](const auto &k) { return k.first == key; });
            keys.emplace_back(key, value);
            return keys;
        };
        const auto live = script(eye, tv);
        const auto pictures = [&](const std::string &name, bool blended) {
            for (const std::string id : {"0", "1"})
            {
                const auto found = materials.find("materials/vgui/maps/mp_test/" + name + id + ".vmt");
                need(found != materials.end() && found->second.find("\"_rt_Camera" + id + "\"") != std::string::npos &&
                         found->second.find("$ignorez") == std::string::npos &&
                         (found->second.find("\"$translucent\" \"1\"") != std::string::npos) == blended,
                     "camera pictures keep the depth test");
            }
            need(materials.size() == 2, "only the camera materials in use are made");
        };
        pictures("camera_solid", false);
        need(live.find("feed.picture = \"vgui/maps/mp_test/camera_solid\"") != live.npos &&
                 live.find("feed.pictureSolid = true") != live.npos,
             "a camera picture that fills its screen writes depth");
        for (const auto &[key, value] : Keys{{"width", "200"}, {"color", "255 255 255 128"}})
        {
            const auto part = script(eye, with(tv, "_set_Background." + key, value));
            pictures("camera", true);
            need(part.find("feed.picture = \"vgui/maps/mp_test/camera\"") != part.npos &&
                     part.find("feed.pictureSolid = true") == part.npos,
                 "a camera picture on a part of its screen stays blended");
        }
        for (const std::string_view part :
             {"CreateClientSidePointCamera( cam.origin, cam.angles, 70.0 )", "cam.panTime = 8.0",
              "cameras[0].feeds.append( feed )", "Hud_SetWidth( HudElement( \"Background\", panel ), 500 )",
              "AddCallback_EntitiesDidLoad( ResourceMap_CreateVguiScreens )", "thread ResourceMap_RunCameras( cameras )"})
            need(live.find(part) != live.npos, std::string(part).c_str());
        need(live.find("SetMonitorId") == live.npos, "cameras leave the game's picture ids alone");
        need(live.find("ReserveCaptureRoom()") < live.find("BeginMovingPIP("), "cameras share the game's capture rooms");
        need(live.find("CaptureStillPIPThenEndMovingPIPThread( slot, still )") != live.npos, "waiting cameras keep a still");
        need(live.find("CountUnused( pictures, pictures.targets ) - 1") != live.npos, "1 still target stays free for the cards");
        need(live.find("Signal( expect PIPSlotState( cam.slot ), \"CancelPIPSnapshot\" )") <
                 live.find("ReleasePIP( expect PIPSlotState( cam.slot ) )"),
             "a still in progress ends before its view is given back");
        need(live.find("feed.idle = $\"vgui/HUD/back\"") != live.npos, "a screen without a picture shows its layout's image");
        const std::string_view overlay = "Hud_SetVisible( HudElement( \"Static\", panel ), false )";
        need(live.find(overlay) != live.npos, "nothing of the layout covers a camera picture");
        need(script(eye, with(tv, "_set_Static.visible", "1")).find(overlay) == std::string::npos, "a set overlay is kept");
        const Keys words{{"", "panel"}, {"_size", "100 50"}, {"_set_State.text", "Ready"}};
        const auto still = script({}, words);
        for (const std::string_view hidden : {"State", "Unset", "Map"})
            need(still.find("Hud_SetVisible( HudElement( \"" + std::string(hidden) + "\", panel ), false )") != still.npos,
                 "a world screen paints only materials");
        need(still.find(overlay) == still.npos, "a screen without a camera keeps its layout");
        need(still.find("Hud_SetText") == still.npos, "a world screen paints no text");
        need(still.find("RuiSetString( rui, \"titleText\", \"Ready\" )") != still.npos, "VGUI text is a world RUI");
        // Pinned by its lower right corner to the centre: 10 50 of 400 x 200 pixels.
        need(still.find("org + right * 0.025 + up * 0.75 ") != still.npos, "VGUI text place");
        need(still.find("RuiTopology_CreatePlane( corner, AnglesToRight( ang ) * 50.0, AnglesToUp( ang ) * -150.0, true )") !=
                 still.npos, "VGUI text size");
        need(live.find("Localize( \"#STATE\" )") != live.npos, "the layout's own text is kept");
        need(script({}, with(words, "_set_State.visible", "0")).find("RuiCreate") == std::string::npos, "hidden VGUI text");
        need(still.find("ResourceMapCamera") == still.npos, "a screen without a camera has no camera code");
        const std::string_view opaque = "        screen.SetTranslucent( false )";
        need(still.find(opaque) != still.npos, "a screen filled by an opaque image writes depth");
        for (const auto &[key, value] : Keys{{"image", "vgui/hud/ring"}, {"image", "vgui/hud/blink"}, {"image", "vgui/hud/none"},
                                             {"color", "255 255 255 128"}, {"visible", "0"}, {"width", "200"}, {"x", "10"}})
            need(script({}, with(words, "_set_Background." + key, value)).find(opaque) == std::string::npos,
                 "a screen that shows the scene behind it stays translucent");
        need(live.find("\n" + std::string(opaque)) == live.npos && live.find("feed.idleSolid = true") != live.npos,
             "a camera screen follows what it shows");
        need(script({}, {}).empty(), "no VGUI keys, no script");
        for (const auto &[camera, keys] : std::vector<std::pair<Keys, Keys>>{
                 {{}, tv}, {with(eye, "_fov", "0"), tv}, {with(eye, "_pan_time", ""), tv}, {eye, with(tv, "_size", "0 90")},
                 {eye, with(tv, "_set_Background.shape", "round")}, {eye, with(tv, "_set_Background.image", "vgui/white")},
                 {eye, with(tv, "_set_Background", "x")}, {eye, with(tv, "_set_Background.visible", "yes")},
                 {{}, with(words, "", "lost")}, {{}, with(words, "", "absent")}, {{}, with(words, "_set_Map.visible", "1")},
                 {{}, with(words, "_set_State.image", "vgui/hud/a")}, {{}, with(words, "_set_Background.text", "x")}})
        {
            bool refused = false;
            try
            {
                script(camera, keys);
            }
            catch (const std::exception &)
            {
                refused = true;
            }
            need(refused, "VGUI and camera keys that cannot work are refused");
        }
    }
    {
        Document bins;
        Entity bin;
        bin.id = bins.next_id++;
        bin.set_property("classname", "prop_dynamic");
        bin.set_property("origin", "8 16 0");
        bin.set_property("rut_bin_loot", "Group");
        bin.set_property("rut_bin_count", "3");
        bins.entities.push_back(bin);
        std::string text;
        for (const auto &f : compile(bins, "mp_bins", nullptr))
        {
            text += f.text;
            need(!f.path.ends_with("nut") || rewire::check_structure(f.text, f.path).empty(), "loot bin script structure");
        }
        need(text.find("\"Group\", 3 )") != std::string::npos &&
                 text.find("AddCallback_EntitiesDidLoad( ResourceMap_FillBins )") != std::string::npos,
             "a bin with its own loot is filled once the map has loaded");
        const auto waits = text.find("FlagWait( \"Survival_LootZonesLoaded\" )");
        need(waits != std::string::npos && waits < text.find("RefreshLootBin( nearest"),
             "a bin gets its own loot after the game has filled it");
        need(text.find("ResourceMap_AddLowerBin") == std::string::npos, "a bin without a lower compartment gets no code for one");
        auto &lower = bins.entities.back();
        lower.set_property("rut_bin_lower_loot", "Lower");
        lower.set_property("rut_bin_lower_count", "2");
        lower.set_property("rut_bin_lower_passives", "PAS_A PAS_B");
        text.clear();
        for (const auto &f : compile(bins, "mp_bins", nullptr))
        {
            text += f.text;
            need(!f.path.ends_with("nut") || rewire::check_structure(f.text, f.path).empty(), "lower compartment script structure");
        }
        const std::string_view add = "\"Lower\", 2, [ \"PAS_A\", \"PAS_B\" ] )";
        const auto first = text.find(add);
        need(first != std::string::npos && text.find(add, first + 1) != std::string::npos,
             "a bin's lower compartment is known to the server and the client");
        lower.set_property("rut_bin_lower_count", "0");
        text.clear();
        for (const auto &f : compile(bins, "mp_bins", nullptr))
            text += f.text;
        need(text.find("ResourceMap_AddLowerBin") == std::string::npos, "0 items turns the lower compartment off");
    }
    {
        // What a game's own scripts lack, the map brings; what they have is left to them.
        Document d;
        const auto add = [&](const char *classname, const char *script) -> Entity & {
            Entity e;
            e.id = d.next_id++;
            e.set_property("classname", classname);
            e.set_property("origin", "8 16 0");
            e.set_property("script_name", script);
            return d.entities.emplace_back(std::move(e));
        };
        add("info_target", "rut_gravity_lift").set_property("rut_lift_height", "640");
        add("prop_door", "CausticLabDoor");
        add("prop_dynamic", "CausticLabAccess");
        auto &bin = add("prop_dynamic", "survival_lootbin");
        bin.set_property("rut_bin_lower_loot", "Lower");
        bin.set_property("rut_bin_lower_count", "2");
        bin.set_property("rut_bin_lower_passives", "PAS_A");
        Catalog without, with;
        with.words.insert("isSecretLoot");
        with.literals.insert("CausticLabAccess");
        const auto written = [&](const Catalog &catalog) {
            std::string text;
            for (const auto &f : compile(d, "mp_lacking", &catalog))
            {
                text += f.text;
                need(!f.path.ends_with("nut") || rewire::check_structure(f.text, f.path).empty(), "lift and lab structure");
            }
            return text;
        };
        const auto lacks = written(without), has = written(with);
        need(lacks.find("ResourceMap_SetUpLab") != lacks.npos && has.find("ResourceMap_SetUpLab") == has.npos,
             "the map brings the lab script only to a game without one");
        need(lacks.find("isSecretLoot") == lacks.npos && has.find("isSecretLoot") != has.npos,
             "an entity member is set only where the game has it");
        for (const auto *text : {&lacks, &has})
            need(text->find(", 70.0, 640.0, 450.0, $\"P_s2s_flap_wind\", \"HoverTank_Emit_EdgeWind\" )") != text->npos,
                 "a lift takes its own keys, then the preset's");
    }
    {
        // Hover tanks placed twice: each has its own instance, 1 interior and 3 ground points, and is spawned once.
        Editor editor;
        ZiplineGameplayState state;
        state.kind = GameplayKind::HoverTank;
        std::string why;
        need(place_zipline_gameplay(editor, state, why) && place_zipline_gameplay(editor, state, why),
             "hover tank placement");
        std::vector<std::pair<ObjectId, std::string>> warned;
        std::string text;
        for (const auto &f : compile(editor.document(), "mp_tanks", nullptr, &warned))
        {
            text += f.text;
            need(!f.path.ends_with("nut") || rewire::check_structure(f.text, f.path).empty(),
                 "hover tank script structure");
        }
        std::set<std::string> instances;
        ObjectId mover{};
        for (const auto &e : editor.document().entities)
            if (!e.property(hover_tank_ground_key).empty())
            {
                instances.insert(e.property("instance_name"));
                mover = e.id;
                need(text.find("thread ResourceMap_SpawnHoverTank( \"" + e.property("instance_name") + "\"") !=
                         std::string::npos, "each hover tank is spawned by its instance");
            }
        need(instances.size() == 2, "hover tanks do not share an instance");
        need(text.find("SpawnHoverTank_Cheap(") == std::string::npos &&
                 text.find("thread ResourceMap_HoldHoverTank( hoverTank, origin, angles )") != std::string::npos &&
                 text.find("ziplineEnts[ 0 ].SetParent( mover") != std::string::npos,
             "hover tanks bob around their place and carry their zipline starts");
        need(!warned.empty(), "a missing zipline launch is reported");
        const auto refused = [&](const char *key, const std::string &value) {
            Editor broken;
            if (!broken.apply_document(editor.document(), why) || !broken.set_entity_property(mover, key, value))
                return false;
            try
            {
                compile(broken.document(), "mp_tanks", nullptr);
            }
            catch (const std::exception &)
            {
                return true;
            }
            return false;
        };
        need(refused("instance_name", *instances.begin() == editor.document().entities.back().property("instance_name")
                                          ? *instances.rbegin() : *instances.begin()),
             "hover tanks sharing an instance are refused");
    }
    {
        // A gamemode's init is passed by name and runs a base init: neither may be called again by a map.
        ScriptCalls calls;
        calls.add("init.gnut", {"global function Base_Init", "void function Base_Init()", "{", "\tScreens_Init()",
                                "\tAddMode( \"mode\", Mode_Init ) // Commented_Init()", "\t/* Blocked_Init()", "\t*/", "}"},
                  true);
        calls.add("screens.nut", {"global function Screens_Init", "void function Screens_Init()", "{",
                                  "\tRemote_RegisterClientFunction( \"Refresh\" )", "}"}, true);
        calls.add("mode.nut", {"global function Mode_Init", "void function Mode_Init()", "{", "\tSetup()", "}",
                               "void function Setup()", "{", "\tScreens_Init()", "}"}, false);
        need(calls.base_references.contains("Mode_Init"), "init passed by name belongs to the game");
        need(!calls.references.contains("Commented_Init") && !calls.references.contains("Blocked_Init"),
             "commented calls are not references");
        need(!calls.references.contains("Base_Init"), "a definition is not a reference");
        need(calls.runs("Mode_Init") == std::set<std::string>{"Mode_Init", "Screens_Init"},
             "init reaches registrations through local functions");
        // Compiled maps: a blocked init is never called, inits sharing a registration run it once, a wider init
        // replaces the one it runs.
        const auto generated = [&](std::vector<Binding> bindings) {
            Catalog catalog;
            Document map;
            map.entities = {world};
            for (auto &b : bindings)
            {
                Entity e;
                e.id = map.entities.size() + 1;
                e.set_property("classname", "info_target");
                e.set_property("script_name", b.value);
                map.entities.push_back(e);
                b.kind = "script_name", b.api = "AddSpawnCallback_ScriptName", b.handler = "OnSpawn", b.function = b.init;
                b.file = b.init + ".nut", b.realm = b.init_realm = "SERVER || CLIENT", b.base = true;
                catalog.bindings.push_back(b);
            }
            std::string text;
            for (const auto &f : compile(map, "mp_test", &catalog))
                text += f.text;
            return text;
        };
        const auto binding = [](std::string value, std::string init, std::set<std::string> runs, std::string blocked) {
            Binding b;
            b.value = std::move(value), b.init = std::move(init), b.init_runs = std::move(runs);
            b.init_blocked = std::move(blocked);
            return b;
        };
        need(generated({binding("a", "Mode_Init", {"Mode_Init", "Screens_Init"}, "Screens_Init")}).find("Mode_Init()") ==
                 std::string::npos, "an init that repeats a game registration is not called");
        const auto shared = generated({binding("a", "A_Init", {"A_Init", "S_Init"}, ""),
                                       binding("b", "B_Init", {"B_Init", "S_Init"}, "")});
        need(shared.find("A_Init()") != std::string::npos && shared.find("B_Init()") == std::string::npos,
             "inits sharing a registration are not both called");
        const auto wider = generated({binding("a", "S_Init", {"S_Init"}, ""),
                                      binding("b", "B_Init", {"B_Init", "S_Init"}, "")});
        need(wider.find("B_Init()") != std::string::npos && wider.find("\tS_Init()") == std::string::npos,
             "an init run by another chosen init is not called again");
    }
    Document empty;
    empty.entities = {world};
    need(compile(empty, "mp_test", nullptr).empty(), "no output for maps without scripts");
    d.scripts[0].text = "global function CodeCallback_MapInit\nvoid function CodeCallback_MapInit()\n{\n}\n";
    bool threw = false;
    try
    {
        compile(d, "mp_test", nullptr);
    }
    catch (const std::exception &)
    {
        threw = true;
    }
    need(threw, "user map init without generated call is refused");
    std::string error;
    need(!validate({{"../x.nut", "SERVER", "", false}}, error), "path traversal refused");
    need(!validate({{"a.nut", "UI", "", false}}, error), "unknown realm refused");

    // A handler that only a map's own entry script has is copied (renamed) with its closure, plus the client
    // create callback of the same map that shares its string; a closure needing level-only globals is refused.
    const auto root = std::filesystem::temp_directory_path() / ("rut_map_scripts_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root / "vscripts" / "mp" / "levels");
    struct Cleanup
    {
        std::filesystem::path p;
        ~Cleanup()
        {
            std::error_code ec;
            std::filesystem::remove_all(p, ec);
        }
    } cleanup{root};
    auto write = [&](const char *name, const char *text) {
        std::ofstream(root / "vscripts" / "mp" / "levels" / name, std::ios::binary) << text;
    };
    write("x_common.nut", "global function CodeCallback_MapInit\nconst float PUSH = 2.0\nvoid function CodeCallback_MapInit()\n{\n}\n"
                          "void function PadInit()\n{\n    foreach ( t in GetEntArrayByScriptName( \"pad_x\" ) )\n        thread PadArea( t )\n}\n"
                          "void function PadArea( entity t )\n{\n    entity trig = CreateEntity( \"trigger_cylinder\" )\n"
                          "    SetTargetName( trig, \"pad_trigger\" )\n    trig.SetRadius( PUSH )\n}\n"
                          "void function BadInit()\n{\n    LevelOnlyHelper()\n}\n"
                          "struct PadData\n{\n    entity ent\n}\nstruct\n{\n    array<PadData> pads\n    int count = 0\n} file\n"
                          "float padHeight = 4.0\n"
                          "void function TallyInit()\n{\n    PadData d\n    file.pads.append( d )\n    file.count += int( padHeight )\n    PadInit()\n}\n");
    write("cl_x.nut", "void function OnPadCreated( entity t )\n{\n    if ( t.GetTargetName() != \"pad_trigger\" )\n        return\n}\n");
    Catalog synthetic;
    synthetic.root = root;
    synthetic.level_only_globals = {"LevelOnlyHelper"};
    Binding pad;
    pad.kind = "script_name";
    pad.value = "pad_x";
    pad.file = "mp/levels/x_common.nut";
    pad.function = "PadInit";
    pad.api = "GetEntArrayByScriptName";
    pad.realm = "SERVER";
    pad.map_entry = true;
    pad.levels = {{"mp_x", "SERVER"}};
    Binding client;
    client.kind = "classname";
    client.classname = "trigger_cylinder";
    client.file = "mp/levels/cl_x.nut";
    client.function = "OnPadCreated";
    client.handler = "OnPadCreated";
    client.api = "AddCreateCallback";
    client.realm = "CLIENT";
    client.levels = {{"mp_x", "CLIENT"}};
    Binding bad = pad;
    bad.value = "bad_x";
    bad.function = "BadInit";
    Binding tally = pad;
    tally.value = "tally_x";
    tally.function = "TallyInit";
    synthetic.bindings = {pad, client, bad, tally};
    Document shipped;
    Entity target;
    target.id = 2;
    target.set_property("classname", "info_target");
    target.set_property("script_name", "pad_x");
    Entity refused = target;
    refused.id = 3;
    refused.set_property("script_name", "bad_x");
    Entity counted = target;
    counted.id = 4;
    counted.set_property("script_name", "tally_x");
    shipped.entities = {world, target, refused, counted};
    const auto copied = compile(shipped, "mp_test", &synthetic);
    need(copied.size() == 2, "copied handler compiled");
    const auto &text = copied[1].text;
    need(text.find("AddCallback_EntitiesDidLoad( ResourceShipped_") != std::string::npos,
         "copied lookup runs after entities load");
    need(text.find("_PUSH = 2.0") != std::string::npos && text.find("trig.SetRadius( ResourceShipped_") != std::string::npos,
         "copied constant renamed");
    need(text.find("AddCreateCallback( \"trigger_cylinder\", ResourceShipped_") != std::string::npos, "linked client copy");
    need(text.find("LevelOnlyHelper") == std::string::npos, "closure needing level-only globals refused");
    need(text.find("ResourceShipped_XCommon_file\n") != std::string::npos && text.find("ResourceShipped_XCommon_file.pads.append") != std::string::npos,
         "copied file struct renamed with its uses");
    need(text.find("struct ResourceShipped_") != std::string::npos && text.find("ResourceShipped_XCommon_padHeight = 4.0") != std::string::npos &&
             text.find("    int count = 0") != std::string::npos,
         "copied types, variables and unrenamed fields");
    need(text.find("ResourceShipped_XCommon_PadInit()\n{") == text.rfind("ResourceShipped_XCommon_PadInit()\n{"), "shared function copied once");
}
}
