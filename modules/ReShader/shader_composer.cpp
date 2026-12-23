// Shader designer backend (merge 2026-12-19, research/merge-20261219/SPEC.md, owner P5).
// Library: engine/res/designer/shader_features/*.json (+ HLSL snippet each), engine/res/designer/shader_families/*/family.json and
// the surface ABI engine/res/designer/shader_families/rut_surface.hlsli. Nothing here names a feature, family, member,
// blend mode or register: all of it is read from those files and from the reflected reference ABI.
//
// Snippet convention: a feature `id` defines `void rut_f_<id>(inputs..., params..., textures..., [SamplerState],
// out outputs...)` in declaration order. Unbound inputs use the port "default" (constant or "input.<member>").
// Names: parameters, textures and uber fields are "<layer>_<name>"; HLSL identifiers are rdp_/rdt_/rdo_/rdb_<ordinal>_.
// Game pixel: the family skeleton is preprocessed (includes inlined, conditionals resolved with the family defines),
// the design parameters are appended to the skeleton's b0 constant buffer after every reflected reference field
// and the RUT_SURFACE line receives the generated surface. Preview: the P9 wrapper receives the same surface with
// one parameter cbuffer at RUT_PARAM_REGISTER whose layout equals the game material buffer, so uber_defaults
// upload unchanged; resources only through RUT_TEXTURE2D/RUT_SAMPLER.
#include "modules/ReShader/shader_composer.hpp"

#include "rapidjson/document.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#undef GetObject

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <set>
#include <sstream>

namespace rsr::shader_design
{
namespace
{
namespace fs = std::filesystem;
using Value = rapidjson::Value;
using Writer = rapidjson::PrettyWriter<rapidjson::StringBuffer>;

struct PortDefault
{
    bool present = false;
    std::string input;         // RutSurfaceInput member when bound to "input.<member>"
    std::vector<float> values; // constant otherwise
};
struct FeatureExtra
{
    std::string snippet;
    std::map<std::string, PortDefault> defaults; // input port -> default
    std::map<std::string, std::string> roles;    // texture -> role hint
};
struct FamilyExtra
{
    std::vector<std::pair<std::string, std::string>> defines, vertex_defines;
    std::string reference_hint;
};
struct Member
{
    std::string name, type;
};
struct SurfaceAbi
{
    fs::path file;
    std::string text;
    std::vector<Member> surface, input;
    std::vector<std::string> blend_modes;
};
struct LibraryState
{
    Library lib;
    fs::path root;
    std::map<std::string, FeatureExtra> features;
    std::map<std::string, FamilyExtra> families;
    SurfaceAbi abi;
};

std::mutex g_mutex;
std::shared_ptr<LibraryState> g_current;
std::vector<std::shared_ptr<LibraryState>> g_retired; // references handed out by library() stay valid

fs::path u8p(const std::string &s)
{
    return fs::path(std::u8string(s.begin(), s.end()));
}

std::optional<std::string> read_text(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    std::ostringstream text;
    text << in.rdbuf();
    std::string s = text.str();
    if (s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
        static_cast<unsigned char>(s[2]) == 0xBF)
        s.erase(0, 3);
    return s;
}

bool write_text(const fs::path &path, const std::string &text)
{
    std::ofstream out(path, std::ios::binary);
    out << text;
    return static_cast<bool>(out);
}

fs::path find_root()
{
    std::vector<fs::path> starts;
    std::vector<wchar_t> buffer(32768);
    const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (n && n < buffer.size())
        starts.push_back(fs::path(buffer.data()).parent_path());
    std::error_code ec;
    if (auto cwd = fs::current_path(ec); !ec)
        starts.push_back(cwd);
    for (const auto &start : starts)
        for (fs::path p = start; !p.empty(); p = p.parent_path())
        {
            if (fs::is_directory(p / "engine/res/designer", ec))
                return p;
            if (p == p.parent_path())
                break;
        }
    return starts.empty() ? fs::path{} : starts.front().parent_path();
}

std::string path_utf8(const fs::path &p)
{
    const auto u = p.generic_u8string();
    return std::string(u.begin(), u.end());
}

bool valid_id(const std::string &s)
{
    static const std::regex id("[a-z][a-z0-9_]*");
    return std::regex_match(s, id);
}

std::string strip_comments(const std::string &text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/')
        {
            while (i < text.size() && text[i] != '\n')
                ++i;
            if (i < text.size())
                out += '\n';
        }
        else if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*')
        {
            const size_t end = text.find("*/", i + 2);
            i = end == std::string::npos ? text.size() : end + 1;
            out += ' ';
        }
        else
            out += text[i];
    }
    return out;
}

// Component count of a scalar/vector type name, 0 when it is not one.
int components(const std::string &type)
{
    static const std::regex vec("(float|int|uint|bool|half)([1-4])?");
    if (type == "color3")
        return 3;
    if (type == "color4")
        return 4;
    std::smatch m;
    if (!std::regex_match(type, m, vec))
        return 0;
    return m[2].matched ? m[2].str()[0] - '0' : 1;
}

std::string hlsl_param_type(const std::string &type)
{
    if (type == "color3")
        return "float3";
    if (type == "color4")
        return "float4";
    if (type == "bool")
        return "uint";
    return type;
}

bool port_type(const std::string &type)
{
    return type == "float" || type == "float2" || type == "float3" || type == "float4";
}

std::optional<std::vector<float>> numbers(const Value &v)
{
    std::vector<float> out;
    if (v.IsNumber())
        out.push_back(static_cast<float>(v.GetDouble()));
    else if (v.IsBool())
        out.push_back(v.GetBool() ? 1.0f : 0.0f);
    else if (v.IsArray())
    {
        for (const auto &x : v.GetArray())
        {
            if (x.IsNumber())
                out.push_back(static_cast<float>(x.GetDouble()));
            else if (x.IsBool())
                out.push_back(x.GetBool() ? 1.0f : 0.0f);
            else
                return std::nullopt;
        }
    }
    else
        return std::nullopt;
    return out;
}

std::string str(const Value &obj, const char *key)
{
    if (obj.IsObject())
        if (auto it = obj.FindMember(key); it != obj.MemberEnd() && it->value.IsString())
            return it->value.GetString();
    return {};
}

std::vector<Member> parse_struct(const std::string &text, const std::string &name)
{
    std::vector<Member> out;
    const std::regex head("struct\\s+" + name + "\\s*\\{([^}]*)\\}");
    std::smatch m;
    if (!std::regex_search(text, m, head))
        return out;
    const std::string body = m[1].str();
    const std::regex decl("([A-Za-z_]\\w*)\\s+([^;]+);");
    for (auto it = std::sregex_iterator(body.begin(), body.end(), decl); it != std::sregex_iterator(); ++it)
    {
        std::stringstream names((*it)[2].str());
        std::string one;
        while (std::getline(names, one, ','))
        {
            one.erase(std::remove_if(one.begin(), one.end(), [](unsigned char c) { return std::isspace(c); }),
                      one.end());
            if (!one.empty())
                out.push_back({one, (*it)[1].str()});
        }
    }
    return out;
}

ParamInfo parse_param(const Value &v, std::vector<std::string> &errors, const std::string &where)
{
    ParamInfo p;
    p.name = str(v, "name");
    p.type = str(v, "type");
    p.label = str(v, "label");
    p.ui = str(v, "ui");
    if (!valid_id(p.name) || !components(p.type) || p.type.rfind("half", 0) == 0 || p.type.rfind("uint", 0) == 0)
        errors.push_back(where + ": parameter needs a lowercase name and a type of float float2 float3 float4 "
                                 "color3 color4 int bool");
    const auto read = [&](const char *key, std::vector<float> &into) {
        if (auto it = v.FindMember(key); it != v.MemberEnd())
        {
            if (auto n = numbers(it->value))
                into = *n;
            else
                errors.push_back(where + ": parameter " + p.name + " has a non-numeric " + key);
        }
    };
    read("default", p.def);
    read("min", p.min);
    read("max", p.max);
    if (auto it = v.FindMember("options"); it != v.MemberEnd() && it->value.IsArray())
        for (const auto &o : it->value.GetArray())
            if (o.IsString())
                p.options.push_back(o.GetString());
    return p;
}

std::shared_ptr<LibraryState> load_library()
{
    auto state = std::make_shared<LibraryState>();
    auto &lib = state->lib;
    state->root = find_root();
    const fs::path base = state->root / "engine/res/designer";
    std::error_code ec;

    state->abi.file = base / "shader_families" / "rut_surface.hlsli";
    if (auto text = read_text(state->abi.file))
    {
        state->abi.text = *text;
        const std::string code = strip_comments(*text);
        state->abi.surface = parse_struct(code, "RutSurface");
        state->abi.input = parse_struct(code, "RutSurfaceInput");
        const std::regex blend("float4\\s+rut_blend_(\\w+)\\s*\\(");
        for (auto it = std::sregex_iterator(code.begin(), code.end(), blend); it != std::sregex_iterator(); ++it)
            state->abi.blend_modes.push_back((*it)[1].str());
        if (state->abi.surface.empty() || state->abi.input.empty())
            lib.errors.push_back(path_utf8(state->abi.file) + ": RutSurface or RutSurfaceInput is missing");
    }
    else
        lib.errors.push_back("Missing surface ABI " + path_utf8(state->abi.file));

    std::vector<fs::path> files;
    for (fs::directory_iterator it(base / "shader_features", ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".json")
            files.push_back(it->path());
    std::sort(files.begin(), files.end());
    for (const auto &file : files)
    {
        const std::string where = path_utf8(file);
        auto text = read_text(file);
        rapidjson::Document doc;
        if (!text || doc.Parse(text->c_str()).HasParseError() || !doc.IsObject() ||
            str(doc, "schema") != "resource-shader-feature-v1")
        {
            lib.errors.push_back(where + ": not a resource-shader-feature-v1 JSON object");
            continue;
        }
        FeatureInfo f;
        FeatureExtra extra;
        f.id = str(doc, "id");
        f.label = str(doc, "label");
        f.category = str(doc, "category");
        f.description = str(doc, "description");
        f.source = file;
        const size_t before = lib.errors.size();
        if (!valid_id(f.id))
            lib.errors.push_back(where + ": invalid feature id");
        if (std::any_of(lib.features.begin(), lib.features.end(), [&](const auto &x) { return x.id == f.id; }))
            lib.errors.push_back(where + ": duplicate feature id " + f.id);
        if (auto it = doc.FindMember("params"); it != doc.MemberEnd() && it->value.IsArray())
            for (const auto &p : it->value.GetArray())
            {
                f.params.push_back(parse_param(p, lib.errors, where));
                auto &added = f.params.back();
                if (added.ui == "blend_mode")
                {
                    // Options are the blend modes the surface ABI defines; the value is the mode index.
                    added.ui = "enum";
                    added.options = state->abi.blend_modes;
                }
            }
        for (const char *key : {"inputs", "outputs"})
            if (auto it = doc.FindMember(key); it != doc.MemberEnd() && it->value.IsArray())
                for (const auto &p : it->value.GetArray())
                {
                    PortInfo port{str(p, "name"), str(p, "type")};
                    if (!valid_id(port.name) || !port_type(port.type))
                        lib.errors.push_back(where + ": port needs a lowercase name and a float..float4 type");
                    if (key[0] == 'i')
                    {
                        PortDefault d;
                        if (auto dv = p.FindMember("default"); dv != p.MemberEnd())
                        {
                            d.present = true;
                            if (dv->value.IsString())
                            {
                                const std::string s = dv->value.GetString();
                                const std::string member = s.rfind("input.", 0) == 0 ? s.substr(6) : std::string{};
                                if (std::none_of(state->abi.input.begin(), state->abi.input.end(),
                                                 [&](const Member &m) { return m.name == member; }))
                                    lib.errors.push_back(where + ": input default " + s +
                                                         " is not a RutSurfaceInput member");
                                d.input = member;
                            }
                            else if (auto n = numbers(dv->value))
                                d.values = *n;
                            else
                                lib.errors.push_back(where + ": input default must be a number, array or input.*");
                        }
                        extra.defaults[port.name] = d;
                        f.inputs.push_back(port);
                    }
                    else
                        f.outputs.push_back(port);
                }
        if (auto it = doc.FindMember("textures"); it != doc.MemberEnd() && it->value.IsArray())
            for (const auto &t : it->value.GetArray())
            {
                const std::string name = t.IsString() ? t.GetString() : str(t, "name");
                if (!valid_id(name))
                    lib.errors.push_back(where + ": invalid texture name");
                f.textures.push_back(name);
                extra.roles[name] = t.IsObject() ? str(t, "role") : std::string{};
            }
        if (f.outputs.empty())
            lib.errors.push_back(where + ": a feature needs at least one output");
        const std::string hlsl = str(doc, "hlsl");
        auto snippet = hlsl.empty() ? std::nullopt : read_text(file.parent_path() / u8p(hlsl));
        if (!snippet)
            lib.errors.push_back(where + ": missing HLSL snippet " + hlsl);
        else if (snippet->find("rut_f_" + f.id + "(") == std::string::npos)
            lib.errors.push_back(where + ": snippet does not define rut_f_" + f.id);
        else
            extra.snippet = *snippet;
        if (lib.errors.size() != before)
            continue;
        state->features[f.id] = std::move(extra);
        lib.features.push_back(std::move(f));
    }

    std::vector<fs::path> families;
    for (fs::directory_iterator it(base / "shader_families", ec), end; !ec && it != end; it.increment(ec))
        if (it->is_directory(ec) && fs::is_regular_file(it->path() / "family.json", ec))
            families.push_back(it->path() / "family.json");
    std::sort(families.begin(), families.end());
    for (const auto &file : families)
    {
        const std::string where = path_utf8(file);
        auto text = read_text(file);
        rapidjson::Document doc;
        if (!text || doc.Parse(text->c_str()).HasParseError() || !doc.IsObject() ||
            str(doc, "schema") != "resource-shader-family-v1")
        {
            lib.errors.push_back(where + ": not a resource-shader-family-v1 JSON object");
            continue;
        }
        FamilyInfo fam;
        FamilyExtra extra;
        fam.id = str(doc, "id");
        fam.label = str(doc, "label");
        fam.material_type = str(doc, "material_type");
        extra.reference_hint = str(doc, "reference_hint");
        const fs::path dir = file.parent_path();
        if (const auto s = str(doc, "skeleton"); !s.empty())
            fam.skeleton = fs::weakly_canonical(dir / u8p(s), ec);
        if (const auto v = str(doc, "vertex"); !v.empty())
            fam.vertex = fs::weakly_canonical(dir / u8p(v), ec);
        for (const char *key : {"defines", "vertex_defines"})
            if (auto it = doc.FindMember(key); it != doc.MemberEnd() && it->value.IsObject())
                for (const auto &d : it->value.GetObject())
                    (key[0] == 'd' ? extra.defines : extra.vertex_defines)
                        .emplace_back(d.name.GetString(), d.value.IsString() ? d.value.GetString() : "1");
        if (auto it = doc.FindMember("surface_outputs"); it != doc.MemberEnd() && it->value.IsArray())
            for (const auto &o : it->value.GetArray())
                if (o.IsString())
                    fam.surface_outputs.push_back(o.GetString());
        if (!valid_id(fam.id) || fam.material_type.empty() || !fs::is_regular_file(fam.skeleton, ec))
        {
            lib.errors.push_back(where + ": family needs an id, a material_type and an existing skeleton");
            continue;
        }
        if (!fam.vertex.empty() && !fs::is_regular_file(fam.vertex, ec))
            lib.errors.push_back(where + ": vertex source is missing");
        state->families[fam.id] = std::move(extra);
        lib.families.push_back(std::move(fam));
    }
    return state;
}

std::shared_ptr<const LibraryState> library_state()
{
    std::lock_guard lock(g_mutex);
    if (!g_current)
        g_current = load_library();
    return g_current;
}

// ---- Minimal HLSL preprocessing: inline #include "x", resolve #if/#ifdef/#ifndef/#elif/#else/#endif. -------------
// #define/#undef lines are kept (the compiler still expands macros) and tracked for conditional evaluation.
class Preprocessor
{
  public:
    std::map<std::string, std::string> defines;
    std::vector<std::string> errors;

    void run(const fs::path &file, std::string &out)
    {
        std::error_code ec;
        const fs::path key = fs::weakly_canonical(file, ec);
        if (active_files_.count(key))
        {
            errors.push_back("Recursive include of " + path_utf8(file));
            return;
        }
        auto text = read_text(file);
        if (!text)
        {
            errors.push_back("Cannot read " + path_utf8(file));
            return;
        }
        active_files_.insert(key);
        struct Frame
        {
            bool parent, active, taken;
        };
        std::vector<Frame> stack;
        const auto active = [&] { return stack.empty() || stack.back().active; };
        std::istringstream lines(*text);
        std::string line;
        while (std::getline(lines, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            while (!line.empty() && line.back() == '\\')
            {
                std::string next;
                if (!std::getline(lines, next))
                    break;
                if (!next.empty() && next.back() == '\r')
                    next.pop_back();
                line.pop_back();
                line += next;
            }
            const size_t first = line.find_first_not_of(" \t");
            if (first == std::string::npos || line[first] != '#')
            {
                if (active())
                    out += line + "\n";
                continue;
            }
            std::string directive = strip_comments(line.substr(first + 1));
            const size_t at = directive.find_first_not_of(" \t");
            directive = at == std::string::npos ? std::string{} : directive.substr(at);
            const size_t sp = directive.find_first_of(" \t(\"<");
            const std::string word = directive.substr(0, sp);
            std::string rest = sp == std::string::npos ? std::string{} : directive.substr(sp);
            rest.erase(0, std::min(rest.size(), rest.find_first_not_of(" \t")));
            while (!rest.empty() && std::isspace(static_cast<unsigned char>(rest.back())))
                rest.pop_back();
            if (word == "if" || word == "ifdef" || word == "ifndef")
            {
                const bool parent = active();
                bool cond = false;
                if (parent)
                    cond = word == "if" ? eval(rest) != 0 : (defines.count(identifier(rest)) != 0) == (word == "ifdef");
                stack.push_back({parent, cond, cond});
            }
            else if (word == "elif" || word == "else")
            {
                if (stack.empty())
                {
                    errors.push_back(path_utf8(file) + ": #" + word + " without #if");
                    continue;
                }
                auto &top = stack.back();
                if (!top.parent || top.taken)
                    top.active = false;
                else
                    top.active = word == "else" ? true : eval(rest) != 0;
                top.taken = top.taken || top.active;
            }
            else if (word == "endif")
            {
                if (stack.empty())
                    errors.push_back(path_utf8(file) + ": #endif without #if");
                else
                    stack.pop_back();
            }
            else if (!active())
                continue;
            else if (word == "include")
            {
                const size_t q = rest.find('"'), e = rest.rfind('"');
                if (q == std::string::npos || e <= q)
                {
                    errors.push_back(path_utf8(file) + ": only quoted includes are supported: " + line);
                    continue;
                }
                run(file.parent_path() / u8p(rest.substr(q + 1, e - q - 1)), out);
            }
            else
            {
                if (word == "define")
                {
                    const std::string name = identifier(rest);
                    std::string value = rest.substr(name.size());
                    if (!value.empty() && value[0] == '(')
                        value.clear(); // function-like: only defined() is meaningful in conditionals
                    value.erase(0, std::min(value.size(), value.find_first_not_of(" \t")));
                    defines[name] = value;
                }
                else if (word == "undef")
                    defines.erase(identifier(rest));
                out += line + "\n";
            }
        }
        if (!stack.empty())
            errors.push_back(path_utf8(file) + ": unterminated #if");
        active_files_.erase(key);
    }

  private:
    std::set<fs::path> active_files_;
    std::vector<std::string> toks_;
    size_t pos_ = 0;
    std::set<std::string> expanding_;

    static std::string identifier(const std::string &s)
    {
        size_t i = 0;
        while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '_'))
            ++i;
        return s.substr(0, i);
    }

    long long eval(const std::string &expr)
    {
        auto saved_toks = std::move(toks_);
        const size_t saved_pos = pos_;
        toks_.clear();
        pos_ = 0;
        for (size_t i = 0; i < expr.size();)
        {
            const char c = expr[i];
            if (std::isspace(static_cast<unsigned char>(c)))
                ++i;
            else if (std::isalpha(static_cast<unsigned char>(c)) || c == '_')
            {
                const std::string id = identifier(expr.substr(i));
                toks_.push_back(id);
                i += id.size();
            }
            else if (std::isdigit(static_cast<unsigned char>(c)))
            {
                size_t j = i;
                while (j < expr.size() && std::isalnum(static_cast<unsigned char>(expr[j])))
                    ++j;
                toks_.push_back(expr.substr(i, j - i));
                i = j;
            }
            else
            {
                static const char *two[] = {"||", "&&", "==", "!=", "<=", ">=", "<<", ">>"};
                std::string op(1, c);
                for (const char *t : two)
                    if (expr.compare(i, 2, t) == 0)
                        op = t;
                toks_.push_back(op);
                i += op.size();
            }
        }
        const long long v = parse_or();
        toks_ = std::move(saved_toks);
        pos_ = saved_pos;
        return v;
    }
    const std::string &peek() const
    {
        static const std::string empty;
        return pos_ < toks_.size() ? toks_[pos_] : empty;
    }
    bool take(const char *t)
    {
        if (peek() == t)
        {
            ++pos_;
            return true;
        }
        return false;
    }
    long long parse_or()
    {
        long long v = parse_and();
        while (take("||"))
            v = (parse_and() != 0) || v;
        return v;
    }
    long long parse_and()
    {
        long long v = parse_cmp();
        while (take("&&"))
            v = (parse_cmp() != 0) && v;
        return v;
    }
    long long parse_cmp()
    {
        long long v = parse_add();
        for (;;)
        {
            if (take("=="))
                v = v == parse_add();
            else if (take("!="))
                v = v != parse_add();
            else if (take("<="))
                v = v <= parse_add();
            else if (take(">="))
                v = v >= parse_add();
            else if (take("<"))
                v = v < parse_add();
            else if (take(">"))
                v = v > parse_add();
            else if (take("&"))
                v = v & parse_add();
            else if (take("|"))
                v = v | parse_add();
            else
                return v;
        }
    }
    long long parse_add()
    {
        long long v = parse_mul();
        for (;;)
        {
            if (take("+"))
                v += parse_mul();
            else if (take("-"))
                v -= parse_mul();
            else
                return v;
        }
    }
    long long parse_mul()
    {
        long long v = parse_unary();
        for (;;)
        {
            if (take("*"))
                v *= parse_unary();
            else if (take("/"))
            {
                const long long d = parse_unary();
                v = d ? v / d : 0;
            }
            else if (take("%"))
            {
                const long long d = parse_unary();
                v = d ? v % d : 0;
            }
            else
                return v;
        }
    }
    long long parse_unary()
    {
        if (take("!"))
            return !parse_unary();
        if (take("-"))
            return -parse_unary();
        if (take("~"))
            return ~parse_unary();
        if (take("("))
        {
            const long long v = parse_or();
            take(")");
            return v;
        }
        const std::string t = peek();
        ++pos_;
        if (t == "defined")
        {
            const bool paren = take("(");
            const std::string name = peek();
            ++pos_;
            if (paren)
                take(")");
            return defines.count(name) != 0;
        }
        if (!t.empty() && std::isdigit(static_cast<unsigned char>(t[0])))
            return std::strtoll(t.c_str(), nullptr, 0);
        auto it = defines.find(t);
        if (it == defines.end() || it->second.empty() || expanding_.count(t))
            return 0;
        expanding_.insert(t);
        const long long v = eval(it->second);
        expanding_.erase(t);
        return v;
    }
};

// ---- Constant-buffer layout of the skeleton's b0 buffer ----------------------------------------------------------
struct BufferText
{
    bool found = false;
    size_t close = 0;    // offset of the closing brace in the text
    unsigned extent = 0; // bytes covered by the declared fields of the resolved variant
    bool packoffset = false;
    std::vector<std::string> errors;
};

std::optional<unsigned> type_bytes(const std::string &type, unsigned count, bool &aligned)
{
    static const std::regex t("(float|int|uint|bool|half|dword|double)([1-4])?(?:x([1-4]))?");
    std::smatch m;
    if (!std::regex_match(type, m, t))
        return std::nullopt;
    const unsigned scalar = m[1] == "double" ? 8u : 4u;
    const unsigned a = m[2].matched ? unsigned(m[2].str()[0] - '0') : 1u;
    unsigned element = a * scalar;
    aligned = count > 1;
    if (m[3].matched) // matrix RxC, column-major: C registers of R components
    {
        const unsigned c = unsigned(m[3].str()[0] - '0');
        element = (c - 1) * 16 + a * scalar;
        aligned = true;
    }
    const unsigned stride = (element + 15) / 16 * 16;
    return (count ? count - 1 : 0) * stride + element;
}

BufferText parse_b0(const std::string &text)
{
    BufferText r;
    static const std::regex head("cbuffer\\s+\\w+\\s*:\\s*register\\s*\\(\\s*b0\\s*\\)\\s*\\{");
    std::smatch m;
    if (!std::regex_search(text, m, head))
        return r;
    const size_t open = static_cast<size_t>(m.position(0) + m.length(0)) - 1;
    int depth = 0;
    for (size_t i = open; i < text.size(); ++i)
    {
        depth += text[i] == '{' ? 1 : text[i] == '}' ? -1 : 0;
        if (depth == 0)
        {
            r.close = i;
            break;
        }
    }
    if (!r.close)
    {
        r.errors.push_back("b0 constant buffer is not closed");
        return r;
    }
    r.found = true;
    const std::string body = strip_comments(text.substr(open + 1, r.close - open - 1));
    static const std::regex field(
        "(?:(?:row_major|column_major|uniform|const)\\s+)*([A-Za-z_]\\w*)\\s+([A-Za-z_]\\w*)\\s*(?:\\[\\s*(\\d+)\\s*\\])?"
        "\\s*(?::\\s*packoffset\\s*\\(\\s*c(\\d+)(?:\\.([xyzw]))?\\s*\\))?\\s*;");
    unsigned sequential = 0;
    for (auto it = std::sregex_iterator(body.begin(), body.end(), field); it != std::sregex_iterator(); ++it)
    {
        const auto &f = *it;
        bool aligned = false;
        const unsigned count = f[3].matched ? unsigned(std::stoul(f[3].str())) : 1u;
        auto bytes = type_bytes(f[1].str(), count, aligned);
        if (!bytes)
        {
            r.errors.push_back("Unrecognised b0 field type " + f[1].str());
            continue;
        }
        unsigned offset;
        if (f[4].matched)
        {
            r.packoffset = true;
            offset = unsigned(std::stoul(f[4].str())) * 16 +
                     (f[5].matched ? unsigned(std::string("xyzw").find(f[5].str()[0])) * 4 : 0u);
        }
        else
        {
            offset = sequential;
            if (aligned || (offset % 16) + *bytes > 16)
                offset = (offset + 15) / 16 * 16;
        }
        sequential = offset + *bytes;
        r.extent = std::max(r.extent, offset + *bytes);
    }
    return r;
}

struct Declared
{
    std::string type, name;
};
// Resources the preprocessed skeleton already declares by explicit register (t/s).
std::map<std::pair<char, int>, Declared> declared_registers(const std::string &text)
{
    std::map<std::pair<char, int>, Declared> out;
    static const std::regex decl("([A-Za-z_]\\w*(?:\\s*<[^>;]*>)?)\\s+([A-Za-z_]\\w*)\\s*(?:\\[[^\\]]*\\])?\\s*:\\s*"
                                 "register\\s*\\(\\s*([ts])(\\d+)\\s*\\)");
    const std::string code = strip_comments(text);
    for (auto it = std::sregex_iterator(code.begin(), code.end(), decl); it != std::sregex_iterator(); ++it)
        out[{(*it)[3].str()[0], std::stoi((*it)[4].str())}] = {(*it)[1].str(), (*it)[2].str()};
    return out;
}

// ---- Reference ABI (output of `shader-native abi` or `shader-native design-reflect`) --------------------------------
struct ReferenceAbi
{
    bool present = false;
    unsigned b0_bytes = 0;
    std::vector<UberField> fields;
    std::map<int, std::string> textures; // 2D texture register -> reflected name
    std::set<int> samplers;
};

std::string scalar_type_name(int scalar, unsigned columns, unsigned rows)
{
    std::string base = scalar == 1 ? "bool" : scalar == 2 ? "int" : scalar == 19 ? "uint" : scalar == 3 ? "float" : "";
    if (base.empty())
        return "raw";
    if (rows > 1)
        return base + std::to_string(rows) + "x" + std::to_string(columns);
    return columns > 1 ? base + std::to_string(columns) : base;
}

unsigned uint_member(const Value &v, const char *key)
{
    if (v.IsObject())
        if (auto it = v.FindMember(key); it != v.MemberEnd() && it->value.IsNumber())
            return static_cast<unsigned>(it->value.GetDouble());
    return 0;
}

ReferenceAbi parse_reference(const std::string &json, std::vector<std::string> &errors)
{
    ReferenceAbi r;
    if (json.empty())
        return r;
    rapidjson::Document doc;
    if (doc.Parse(json.c_str()).HasParseError() || !doc.IsObject())
    {
        errors.push_back("Reference ABI is not valid JSON");
        return r;
    }
    const Value *root = &doc;
    if (auto it = doc.FindMember("abi"); it != doc.MemberEnd() && it->value.IsObject())
        root = &it->value;
    auto stages = root->FindMember("stages");
    if (stages == root->MemberEnd() || !stages->value.IsArray())
    {
        errors.push_back("Reference ABI has no stages");
        return r;
    }
    std::set<std::pair<std::string, unsigned>> seen;
    for (const auto &stage : stages->value.GetArray())
    {
        if (str(stage, "stage") != "pixel")
            continue;
        auto variants = stage.FindMember("variants");
        if (variants == stage.MemberEnd() || !variants->value.IsArray())
            continue;
        for (const auto &variant : variants->value.GetArray())
        {
            auto abi = variant.FindMember("abi");
            if (abi == variant.MemberEnd() || !abi->value.IsObject())
                continue;
            r.present = true;
            if (auto res = abi->value.FindMember("resources"); res != abi->value.MemberEnd() && res->value.IsArray())
                for (const auto &b : res->value.GetArray())
                {
                    const unsigned kind = uint_member(b, "kind"), first = uint_member(b, "first");
                    if (kind == 2 && uint_member(b, "dimension") == 4 && uint_member(b, "count") == 1)
                        r.textures[static_cast<int>(first)] = str(b, "name");
                    else if (kind == 3)
                        r.samplers.insert(static_cast<int>(first));
                }
            if (auto cbs = abi->value.FindMember("constant_buffers");
                cbs != abi->value.MemberEnd() && cbs->value.IsArray())
                for (const auto &cb : cbs->value.GetArray())
                {
                    auto regs = cb.FindMember("registers");
                    if (regs == cb.MemberEnd() || !regs->value.IsArray() || regs->value.Empty() ||
                        uint_member(regs->value[0], "first") != 0)
                        continue;
                    r.b0_bytes = std::max(r.b0_bytes, uint_member(cb, "bytes"));
                    auto fields = cb.FindMember("fields");
                    if (fields == cb.MemberEnd() || !fields->value.IsArray())
                        continue;
                    for (const auto &f : fields->value.GetArray())
                    {
                        UberField u;
                        u.name = str(f, "name");
                        u.offset = uint_member(f, "offset");
                        u.size = uint_member(f, "bytes");
                        u.preserved = true;
                        if (auto t = f.FindMember("type"); t != f.MemberEnd())
                            u.type = scalar_type_name(static_cast<int>(uint_member(t->value, "scalar_type")),
                                                      uint_member(t->value, "columns"), uint_member(t->value, "rows"));
                        r.b0_bytes = std::max(r.b0_bytes, u.offset + u.size);
                        if (seen.insert({u.name, u.offset}).second)
                            r.fields.push_back(u);
                    }
                }
        }
    }
    if (!r.present)
        errors.push_back("Reference ABI has no reflected pixel variant");
    std::sort(r.fields.begin(), r.fields.end(), [](const auto &a, const auto &b) { return a.offset < b.offset; });
    return r;
}

// ---- Generation ----------------------------------------------------------------------------------------------------
std::string number(float v)
{
    char buffer[48];
    std::snprintf(buffer, sizeof buffer, "%.9g", static_cast<double>(v));
    std::string s = buffer;
    if (s.find_first_of(".eEn") == std::string::npos)
        s += ".0";
    return s;
}

std::string constant(const std::vector<float> &values, const std::string &type)
{
    const int n = components(type);
    std::string out = type + "(";
    for (int i = 0; i < n; ++i)
        out += (i ? ", " : "") + number(values.size() == 1 ? values[0] : values[static_cast<size_t>(i)]);
    return out + ")";
}

std::uint64_t fnv(const std::string &s, std::uint64_t h = 1469598103934665603ull)
{
    for (unsigned char c : s)
        h = (h ^ c) * 1099511628211ull;
    return h;
}

struct Expr
{
    std::string code, type;
};
struct ParamSlot
{
    std::string name, hlsl, type;
    std::vector<float> values;
    unsigned offset = 0, size = 0;
};
struct TexSlot
{
    std::string name, hlsl, role;
    int reg = -1;
};

std::string cast(const Expr &e, const std::string &type)
{
    return e.type == type ? e.code : "rut_as_" + type + "(" + e.code + ")";
}

// Place the next field with HLSL constant-buffer packing (no straddling of 16-byte registers).
unsigned pack(unsigned &cursor, unsigned bytes)
{
    if ((cursor % 16) + bytes > 16)
        cursor = (cursor + 15) / 16 * 16;
    const unsigned at = cursor;
    cursor += bytes;
    return at;
}

std::string packoffset(unsigned offset)
{
    return std::string("packoffset(c") + std::to_string(offset / 16) + "." + "xyzw"[(offset % 16) / 4] + ")";
}

std::string canonical(const std::string &s)
{
    std::string out;
    for (char c : s)
        if (std::isalnum(static_cast<unsigned char>(c)))
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string role_key(const std::string &role)
{
    std::string k = canonical(role);
    if (k.size() > 7 && k.compare(k.size() - 7, 7, "texture") == 0)
        k.resize(k.size() - 7);
    return k;
}

void replace_hook(std::string &text, const std::string &with, bool append_if_missing, bool &found)
{
    static const std::regex hook("(^|\\n)[ \\t]*RUT_SURFACE[ \\t]*(?=\\r?\\n|$)");
    std::smatch m;
    found = std::regex_search(text, m, hook);
    if (found)
    {
        const size_t at = static_cast<size_t>(m.position(0)) + static_cast<size_t>(m[1].length());
        text.replace(at, static_cast<size_t>(m.length(0) - m[1].length()), with);
    }
    else if (append_if_missing)
        text += "\n" + with;
}
} // namespace

const Library &library()
{
    return library_state()->lib;
}

void reload_library()
{
    auto fresh = load_library();
    std::lock_guard lock(g_mutex);
    if (g_current)
        g_retired.push_back(g_current);
    g_current = std::move(fresh);
}

Composed compose(const std::string &design_json, const std::string &reference_abi_json)
{
    Composed out;
    auto &errors = out.errors;
    const auto state = library_state();
    const LibraryState &lib = *state;
    for (const auto &e : lib.lib.errors)
        errors.push_back("library: " + e);

    rapidjson::Document design;
    if (design.Parse(design_json.c_str()).HasParseError() || !design.IsObject() ||
        str(design, "schema") != "resource-shader-design-v1")
    {
        errors.push_back("Design is not a resource-shader-design-v1 JSON object");
        return out;
    }
    if (!valid_id(str(design, "name")))
        errors.push_back("Design name must match [a-z][a-z0-9_]*");
    const std::string family_id = str(design, "family");
    const auto family = std::find_if(lib.lib.families.begin(), lib.lib.families.end(),
                                     [&](const FamilyInfo &f) { return f.id == family_id; });
    if (family == lib.lib.families.end())
    {
        errors.push_back("Unknown family " + family_id);
        return out;
    }
    const FamilyExtra &family_extra = lib.families.at(family_id);

    // Layers -> params, textures and the surface body.
    std::vector<ParamSlot> params;
    std::vector<TexSlot> textures;
    std::vector<std::string> snippets;
    std::set<std::string> snippet_ids, names;
    std::string body;
    std::map<std::string, std::map<std::string, Expr>> ports; // layer -> port -> expression
    const auto unique_name = [&](const std::string &name, const std::string &where) {
        if (!names.insert(name).second)
            errors.push_back(where + ": name " + name + " collides with another layer's parameter or texture");
    };
    const auto input_member = [&](const std::string &name) -> const Member * {
        for (const auto &m : lib.abi.input)
            if (m.name == name)
                return &m;
        return nullptr;
    };
    const auto resolve = [&](const Value &v, const std::string &type, const std::string &where) -> std::optional<Expr> {
        if (v.IsString())
        {
            const std::string s = v.GetString();
            const size_t dot = s.find('.');
            if (dot == std::string::npos)
            {
                errors.push_back(where + ": binding " + s + " must be layer.port or input.member");
                return std::nullopt;
            }
            const std::string owner = s.substr(0, dot), port = s.substr(dot + 1);
            if (owner == "input")
            {
                if (const Member *m = input_member(port); m && port_type(m->type))
                    return Expr{"i." + port, m->type};
                errors.push_back(where + ": " + s + " is not a RutSurfaceInput member");
                return std::nullopt;
            }
            auto layer = ports.find(owner);
            if (layer == ports.end() || !layer->second.count(port))
            {
                errors.push_back(where + ": " + s + " does not name an output of an earlier layer");
                return std::nullopt;
            }
            return layer->second.at(port);
        }
        auto n = numbers(v);
        if (!n || (n->size() != 1 && static_cast<int>(n->size()) != components(type)))
        {
            errors.push_back(where + ": constant needs 1 or " + std::to_string(components(type)) + " numbers");
            return std::nullopt;
        }
        return Expr{constant(*n, type), type};
    };

    size_t layer_index = 0;
    const auto layers_it = design.FindMember("layers");
    if (layers_it == design.MemberEnd() || !layers_it->value.IsArray())
        errors.push_back("Design has no layers array");
    else
        for (const auto &layer : layers_it->value.GetArray())
        {
            const std::string id = str(layer, "id"), feature_id = str(layer, "feature");
            // HLSL names use the layer ordinal and a per-kind prefix, so no two generated names can collide.
            const std::string ordinal = std::to_string(layer_index++);
            const std::string where = "layer " + id;
            if (!valid_id(id) || id == "input" || ports.count(id))
            {
                errors.push_back("Layer id " + id + " must be unique, lowercase and not 'input'");
                continue;
            }
            const auto fit = std::find_if(lib.lib.features.begin(), lib.lib.features.end(),
                                          [&](const FeatureInfo &f) { return f.id == feature_id; });
            if (fit == lib.lib.features.end())
            {
                errors.push_back(where + ": unknown feature " + feature_id);
                ports[id];
                continue;
            }
            const FeatureInfo &feature = *fit;
            const FeatureExtra &extra = lib.features.at(feature.id);
            bool enabled = true;
            if (auto e = layer.FindMember("enabled"); e != layer.MemberEnd() && e->value.IsBool())
                enabled = e->value.GetBool();
            const Value *bound_inputs = nullptr, *bound_params = nullptr;
            if (auto b = layer.FindMember("inputs"); b != layer.MemberEnd() && b->value.IsObject())
                bound_inputs = &b->value;
            if (auto b = layer.FindMember("params"); b != layer.MemberEnd() && b->value.IsObject())
                bound_params = &b->value;
            if (bound_inputs)
                for (const auto &m : bound_inputs->GetObject())
                    if (std::none_of(feature.inputs.begin(), feature.inputs.end(),
                                     [&](const PortInfo &p) { return p.name == m.name.GetString(); }))
                        errors.push_back(where + ": feature " + feature.id + " has no input " + m.name.GetString());
            // Texture parameters carry the bound file path (string) in "params", as the designer saves them.
            if (bound_params)
                for (const auto &m : bound_params->GetObject())
                    if (std::none_of(feature.params.begin(), feature.params.end(),
                                     [&](const ParamInfo &p) { return p.name == m.name.GetString(); }) &&
                        !(m.value.IsString() && std::find(feature.textures.begin(), feature.textures.end(),
                                                          m.name.GetString()) != feature.textures.end()))
                        errors.push_back(where + ": feature " + feature.id + " has no parameter " +
                                         m.name.GetString());

            std::vector<Expr> inputs;
            for (const auto &port : feature.inputs)
            {
                std::optional<Expr> e;
                const std::string pw = where + " input " + port.name;
                if (bound_inputs && bound_inputs->HasMember(port.name.c_str()))
                    e = resolve((*bound_inputs)[port.name.c_str()], port.type, pw);
                else if (auto d = extra.defaults.find(port.name); d != extra.defaults.end() && d->second.present)
                {
                    if (!d->second.input.empty())
                    {
                        if (const Member *m = input_member(d->second.input))
                            e = Expr{"i." + d->second.input, m->type};
                    }
                    else if (d->second.values.size() == 1 ||
                             static_cast<int>(d->second.values.size()) == components(port.type))
                        e = Expr{constant(d->second.values, port.type), port.type};
                    else
                        errors.push_back(pw + ": default has the wrong component count");
                }
                else
                    errors.push_back(pw + " is not bound and the feature declares no default");
                inputs.push_back(e ? Expr{cast(*e, port.type), port.type} : Expr{"(" + port.type + ")0", port.type});
            }
            auto &own = ports[id];
            if (!enabled)
            {
                // Bypass: each output passes the first input of its type through, otherwise zero.
                for (const auto &port : feature.outputs)
                {
                    auto same = std::find_if(inputs.begin(), inputs.end(),
                                             [&](const Expr &e) { return e.type == port.type; });
                    own[port.name] = same != inputs.end() ? *same : Expr{"(" + port.type + ")0", port.type};
                }
                continue;
            }
            if (snippet_ids.insert(feature.id).second)
                snippets.push_back(extra.snippet);
            std::vector<std::string> args;
            for (const auto &e : inputs)
                args.push_back(e.code);
            for (const auto &p : feature.params)
            {
                ParamSlot slot;
                slot.name = id + "_" + p.name;
                slot.hlsl = "rdp_" + ordinal + "_" + p.name;
                slot.type = hlsl_param_type(p.type);
                unique_name(slot.name, where);
                const int n = components(p.type);
                slot.values = p.def;
                if (bound_params && bound_params->HasMember(p.name.c_str()))
                {
                    auto v = numbers((*bound_params)[p.name.c_str()]);
                    if (!v)
                        errors.push_back(where + ": parameter " + p.name + " must be numeric");
                    else
                        slot.values = *v;
                }
                if (slot.values.size() == 1 && n > 1)
                    slot.values.assign(static_cast<size_t>(n), slot.values[0]);
                if (slot.values.empty())
                    slot.values.assign(static_cast<size_t>(n), 0.0f);
                if (static_cast<int>(slot.values.size()) != n)
                    errors.push_back(where + ": parameter " + p.name + " needs " + std::to_string(n) + " values");
                slot.values.resize(static_cast<size_t>(n));
                slot.size = static_cast<unsigned>(n) * 4u;
                args.push_back(slot.hlsl);
                params.push_back(std::move(slot));
            }
            for (const auto &t : feature.textures)
            {
                TexSlot slot;
                slot.name = id + "_" + t;
                slot.hlsl = "rdt_" + ordinal + "_" + t;
                unique_name(slot.name, where);
                if (auto r = extra.roles.find(t); r != extra.roles.end())
                    slot.role = r->second;
                args.push_back(slot.hlsl);
                textures.push_back(std::move(slot));
            }
            if (!feature.textures.empty())
                args.push_back("rut_sampler");
            for (const auto &port : feature.outputs)
            {
                const std::string var = "rdo_" + ordinal + "_" + port.name;
                body += "    " + port.type + " " + var + ";\n";
                args.push_back(var);
                own[port.name] = Expr{var, port.type};
            }
            body += "    rut_f_" + feature.id + "(";
            for (size_t a = 0; a < args.size(); ++a)
                body += (a ? ", " : "") + args[a];
            body += ");\n";

            // Optional layer blend (mode name from the surface ABI): each output is blended over the first input
            // of the same type; the opacity is a live parameter "<layer>_blend_opacity".
            if (auto b = layer.FindMember("blend"); b != layer.MemberEnd() && !b->value.IsNull())
            {
                const std::string mode = b->value.IsString() ? b->value.GetString() : str(b->value, "mode");
                float opacity = 1.0f;
                if (b->value.IsObject())
                    if (auto o = b->value.FindMember("opacity"); o != b->value.MemberEnd() && o->value.IsNumber())
                        opacity = static_cast<float>(o->value.GetDouble());
                if (std::find(lib.abi.blend_modes.begin(), lib.abi.blend_modes.end(), mode) ==
                    lib.abi.blend_modes.end())
                    errors.push_back(where + ": unknown blend mode " + mode);
                else
                {
                    ParamSlot slot{id + "_blend_opacity", "rdb_" + ordinal, "float", {opacity}, 0, 4};
                    unique_name(slot.name, where);
                    for (const auto &port : feature.outputs)
                    {
                        auto base = std::find_if(inputs.begin(), inputs.end(),
                                                 [&](const Expr &e) { return e.type == port.type; });
                        if (base == inputs.end())
                            continue;
                        const std::string var = own[port.name].code;
                        body += "    " + var + " = rut_as_" + port.type + "(lerp(rut_as_float4(" + base->code +
                                "), rut_blend_" + mode + "(rut_as_float4(" + base->code + "), rut_as_float4(" + var +
                                ")), saturate(" + slot.hlsl + ")));\n";
                    }
                    params.push_back(std::move(slot));
                }
            }
        }

    std::string assign;
    if (auto o = design.FindMember("outputs"); o != design.MemberEnd() && o->value.IsObject())
        for (const auto &m : o->value.GetObject())
        {
            const std::string member = m.name.GetString();
            const auto it = std::find_if(lib.abi.surface.begin(), lib.abi.surface.end(),
                                         [&](const Member &x) { return x.name == member; });
            if (it == lib.abi.surface.end())
            {
                errors.push_back("Output " + member + " is not a RutSurface member");
                continue;
            }
            if (auto e = resolve(m.value, it->type, "output " + member))
                assign += "    s." + member + " = " + cast(*e, it->type) + ";\n";
        }
    else
        errors.push_back("Design has no outputs object");

    // Game skeleton, preprocessed with the family defines.
    Preprocessor game_pre;
    std::string defines_text;
    for (const auto &[k, v] : family_extra.defines)
    {
        game_pre.defines[k] = v;
        defines_text += "#define " + k + " " + v + "\n";
    }
    std::string skeleton;
    game_pre.run(family->skeleton, skeleton);
    for (const auto &e : game_pre.errors)
        errors.push_back("skeleton: " + e);
    const BufferText b0 = parse_b0(skeleton);
    for (const auto &e : b0.errors)
        errors.push_back("skeleton: " + e);
    const auto declared = declared_registers(skeleton);

    std::vector<std::string> reference_errors;
    const ReferenceAbi reference = parse_reference(reference_abi_json, reference_errors);
    for (const auto &e : reference_errors)
        errors.push_back("reference: " + e);

    // Texture registers: reflected reference registers (role-matched first), else registers the skeleton leaves free.
    std::set<int> used;
    std::string game_decl, preview_decl;
    for (auto &t : textures)
    {
        if (reference.present)
        {
            const std::string key = role_key(t.role);
            for (const auto &[reg, name] : reference.textures)
                if (!used.count(reg) && !key.empty() && canonical(name).find(key) != std::string::npos)
                {
                    t.reg = reg;
                    break;
                }
            if (t.reg < 0)
                for (const auto &[reg, name] : reference.textures)
                    if (!used.count(reg))
                    {
                        t.reg = reg;
                        break;
                    }
            if (t.reg < 0)
            {
                errors.push_back("The family reference reflects " + std::to_string(reference.textures.size()) +
                                 " 2D texture registers; the design needs " + std::to_string(textures.size()));
                continue;
            }
        }
        else
            for (int reg = 0; t.reg < 0; ++reg)
                if (!used.count(reg) && !declared.count({'t', reg}))
                    t.reg = reg;
        used.insert(t.reg);
        if (auto d = declared.find({'t', t.reg}); d != declared.end())
        {
            std::string type = d->second.type;
            type.erase(std::remove_if(type.begin(), type.end(), [](unsigned char c) { return std::isspace(c); }),
                       type.end());
            if (type != "Texture2D" && type != "Texture2D<float4>")
                errors.push_back("Register t" + std::to_string(t.reg) + " is declared by the skeleton as " +
                                 d->second.type + ", not a 2D texture");
            game_decl += "#define " + t.hlsl + " " + d->second.name + "\n";
        }
        else
            game_decl += "Texture2D<float4> " + t.hlsl + " : register(t" + std::to_string(t.reg) + ");\n";
        preview_decl += "RUT_TEXTURE2D(" + t.hlsl + ", " + std::to_string(t.reg) + ");\n";
        out.textures.push_back({t.name, t.role, t.reg});
    }
    if (!textures.empty())
    {
        int sampler = -1;
        std::string alias;
        for (const auto &[key, d] : declared)
            if (key.first == 's' && (!reference.present || reference.samplers.count(key.second)))
            {
                sampler = key.second;
                alias = d.name;
                break;
            }
        if (sampler < 0)
            sampler = reference.samplers.empty() ? 0 : *reference.samplers.begin();
        game_decl += alias.empty() ? "SamplerState rut_sampler : register(s" + std::to_string(sampler) + ");\n"
                                   : "#define rut_sampler " + alias + "\n";
        preview_decl += "RUT_SAMPLER(rut_sampler, " + std::to_string(sampler) + ");\n";
    }

    // Material buffer: reference fields keep their reflected offsets, design parameters follow (16-byte packed).
    const unsigned base = (std::max(reference.b0_bytes, b0.extent) + 15) / 16 * 16;
    unsigned cursor = base;
    for (auto &p : params)
        p.offset = pack(cursor, p.size);
    const unsigned total = (cursor + 15) / 16 * 16;
    out.uber = reference.fields;
    out.uber_defaults.assign(total, 0);
    std::string game_fields, preview_fields;
    if (!params.empty() && base)
        preview_fields += "    float4 rut_reserved[" + std::to_string(base / 16) + "];\n";
    for (const auto &p : params)
    {
        out.uber.push_back({p.name, p.type, p.offset, p.size, false});
        for (size_t c = 0; c < p.values.size(); ++c)
        {
            std::uint32_t bits;
            if (p.type.rfind("float", 0) == 0)
                std::memcpy(&bits, &p.values[c], 4);
            else if (p.type.rfind("int", 0) == 0)
                bits = static_cast<std::uint32_t>(static_cast<std::int32_t>(p.values[c]));
            else
                bits = p.values[c] != 0.0f ? 1u : 0u;
            std::memcpy(out.uber_defaults.data() + p.offset + c * 4, &bits, 4);
        }
        game_fields += "    " + p.type + " " + p.hlsl + " : " + packoffset(p.offset) + ";\n";
        preview_fields += "    RUT_PARAM(" + p.type + ", " + p.hlsl + ");\n";
    }

    std::string blend_dispatch = "float4 rut_blend_by_index(int mode, float4 base, float4 layer)\n{\n";
    for (size_t m = 0; m < lib.abi.blend_modes.size(); ++m)
        blend_dispatch += "    if (mode == " + std::to_string(m) + ")\n        return rut_blend_" +
                          lib.abi.blend_modes[m] + "(base, layer);\n";
    blend_dispatch += "    return layer;\n}\n";
    const std::string function = "RutSurface rut_surface(RutSurfaceInput i)\n{\n    RutSurface s = rut_default_surface();\n" +
                                 body + assign + "    return s;\n}\n";
    std::string shared = blend_dispatch;
    for (const auto &s : snippets)
        shared += s + "\n";
    shared += function;
    const std::string banner = "// Generated by RUT shader designer (resource-shader-design-v1), family " + family_id +
                               ". Regenerate from the design instead of editing.\n";

    out.surface_hlsl = banner + lib.abi.text + "\n" + preview_decl;
    if (!params.empty())
        out.surface_hlsl += "cbuffer RutDesignParams : register(RUT_PARAM_REGISTER)\n{\n" + preview_fields + "};\n";
    out.surface_hlsl += shared;

    // Game pixel: inject parameters into the skeleton's b0 buffer, then the surface at the RUT_SURFACE line.
    std::string game = skeleton;
    if (!params.empty())
    {
        if (b0.found && !b0.packoffset && b0.extent)
            errors.push_back("The skeleton's b0 buffer declares no packoffsets; design parameters need explicit "
                             "offsets after the reflected reference fields");
        if (b0.found)
            game.insert(b0.close, "    // design parameters (after the reflected material fields)\n" + game_fields);
        else
            game_decl += "cbuffer RutDesignParams : register(b0)\n{\n" + game_fields + "};\n";
    }
    bool hooked = false;
    replace_hook(game, lib.abi.text + "\n" + game_decl + shared, false, hooked);
    if (!hooked)
        errors.push_back("Family skeleton has no RUT_SURFACE line");
    out.game_pixel_hlsl = banner + defines_text + game;

    // Preview: the material preview compiles engine/res/designer/rut_preview_surface.hlsl (resource macros, entry points,
    // RUT_PARAM_REGISTER) and appends this text, so it is the macro-only surface code (one parameter cbuffer).
    out.preview_hlsl = out.surface_hlsl;

    out.topology_hash = fnv(out.preview_hlsl, fnv(out.game_pixel_hlsl));
    out.value_hash = fnv(std::string(out.uber_defaults.begin(), out.uber_defaults.end()));
    return out;
}

namespace
{
void write_strings(Writer &w, const char *key, const std::vector<std::string> &values)
{
    w.Key(key);
    w.StartArray();
    for (const auto &v : values)
        w.String(v.c_str());
    w.EndArray();
}
void write_floats(Writer &w, const char *key, const std::vector<float> &values)
{
    w.Key(key);
    w.StartArray();
    for (float v : values)
        w.Double(static_cast<double>(v));
    w.EndArray();
}
void write_kv(Writer &w, const char *key, const std::string &value)
{
    w.Key(key);
    w.String(value.c_str());
}
void write_uber(Writer &w, const std::vector<UberField> &uber)
{
    w.StartArray();
    for (const auto &f : uber)
    {
        w.StartObject();
        write_kv(w, "name", f.name);
        write_kv(w, "type", f.type);
        w.Key("offset");
        w.Uint(f.offset);
        w.Key("size");
        w.Uint(f.size);
        w.Key("preserved");
        w.Bool(f.preserved);
        w.EndObject();
    }
    w.EndArray();
}
std::string hex64(std::uint64_t v)
{
    char b[24];
    std::snprintf(b, sizeof b, "0x%016llX", static_cast<unsigned long long>(v));
    return b;
}

int print_features()
{
    const auto state = library_state();
    rapidjson::StringBuffer sb;
    Writer w(sb);
    w.StartObject();
    write_kv(w, "schema", "resource-shader-features-v1");
    w.Key("features");
    w.StartArray();
    for (const auto &f : state->lib.features)
    {
        const auto &extra = state->features.at(f.id);
        w.StartObject();
        write_kv(w, "id", f.id);
        write_kv(w, "label", f.label);
        write_kv(w, "category", f.category);
        write_kv(w, "description", f.description);
        write_kv(w, "source", path_utf8(f.source));
        w.Key("params");
        w.StartArray();
        for (const auto &p : f.params)
        {
            w.StartObject();
            write_kv(w, "name", p.name);
            write_kv(w, "type", p.type);
            write_kv(w, "label", p.label);
            write_kv(w, "ui", p.ui);
            write_floats(w, "default", p.def);
            write_floats(w, "min", p.min);
            write_floats(w, "max", p.max);
            write_strings(w, "options", p.options);
            w.EndObject();
        }
        w.EndArray();
        for (const bool is_input : {true, false})
        {
            w.Key(is_input ? "inputs" : "outputs");
            w.StartArray();
            for (const auto &p : is_input ? f.inputs : f.outputs)
            {
                w.StartObject();
                write_kv(w, "name", p.name);
                write_kv(w, "type", p.type);
                if (is_input)
                    if (auto d = extra.defaults.find(p.name); d != extra.defaults.end() && d->second.present)
                    {
                        if (!d->second.input.empty())
                            write_kv(w, "default", "input." + d->second.input);
                        else
                            write_floats(w, "default", d->second.values);
                    }
                w.EndObject();
            }
            w.EndArray();
        }
        w.Key("textures");
        w.StartArray();
        for (const auto &t : f.textures)
        {
            w.StartObject();
            write_kv(w, "name", t);
            auto r = extra.roles.find(t);
            write_kv(w, "role", r == extra.roles.end() ? std::string{} : r->second);
            w.EndObject();
        }
        w.EndArray();
        w.EndObject();
    }
    w.EndArray();
    write_strings(w, "blend_modes", state->abi.blend_modes);
    std::vector<std::string> members, inputs;
    for (const auto &m : state->abi.surface)
        members.push_back(m.name + ":" + m.type);
    for (const auto &m : state->abi.input)
        inputs.push_back(m.name + ":" + m.type);
    write_strings(w, "surface_members", members);
    write_strings(w, "input_members", inputs);
    write_strings(w, "errors", state->lib.errors);
    w.EndObject();
    std::cout << sb.GetString() << "\n";
    return state->lib.errors.empty() ? 0 : 1;
}

int print_families()
{
    const auto state = library_state();
    rapidjson::StringBuffer sb;
    Writer w(sb);
    w.StartObject();
    write_kv(w, "schema", "resource-shader-families-v1");
    w.Key("families");
    w.StartArray();
    for (const auto &f : state->lib.families)
    {
        const auto &extra = state->families.at(f.id);
        w.StartObject();
        write_kv(w, "id", f.id);
        write_kv(w, "label", f.label);
        write_kv(w, "material_type", f.material_type);
        write_kv(w, "skeleton", path_utf8(f.skeleton));
        write_kv(w, "vertex", path_utf8(f.vertex));
        write_kv(w, "reference_hint", extra.reference_hint);
        for (const bool pixel : {true, false})
        {
            w.Key(pixel ? "defines" : "vertex_defines");
            w.StartObject();
            for (const auto &[k, v] : pixel ? extra.defines : extra.vertex_defines)
            {
                w.Key(k.c_str());
                w.String(v.c_str());
            }
            w.EndObject();
        }
        write_strings(w, "surface_outputs", f.surface_outputs);
        w.EndObject();
    }
    w.EndArray();
    write_strings(w, "errors", state->lib.errors);
    w.EndObject();
    std::cout << sb.GetString() << "\n";
    return state->lib.errors.empty() ? 0 : 1;
}

int compose_cli(const std::vector<std::string> &args)
{
    std::string design_path, output, abi_path;
    for (size_t i = 1; i < args.size(); ++i)
    {
        if ((args[i] == "-o" || args[i] == "--output") && i + 1 < args.size())
            output = args[++i];
        else if (args[i] == "--reference-abi" && i + 1 < args.size())
            abi_path = args[++i];
        else if (design_path.empty() && args[i].rfind("-", 0) != 0)
            design_path = args[i];
        else
        {
            std::cerr << "Unknown argument " << args[i] << "\n";
            return 2;
        }
    }
    if (design_path.empty() || output.empty())
    {
        std::cerr << "Usage: RUT shader-design compose DESIGN.json -o NEW_DIR [--reference-abi ABI.json]\n";
        return 2;
    }
    const fs::path dir = u8p(output);
    std::error_code ec;
    if (fs::exists(dir, ec))
    {
        std::cerr << "Output must be a new directory: " << output << "\n";
        return 2;
    }
    auto design = read_text(u8p(design_path));
    if (!design)
    {
        std::cerr << "Cannot read " << design_path << "\n";
        return 2;
    }
    std::string abi;
    if (!abi_path.empty())
    {
        auto text = read_text(u8p(abi_path));
        if (!text)
        {
            std::cerr << "Cannot read " << abi_path << "\n";
            return 2;
        }
        abi = *text;
    }
    const Composed c = compose(*design, abi);
    if (!fs::create_directories(dir, ec) || ec)
    {
        std::cerr << "Cannot create " << output << "\n";
        return 2;
    }
    bool ok = write_text(dir / "surface.hlsli", c.surface_hlsl) && write_text(dir / "pixel.hlsl", c.game_pixel_hlsl) &&
              write_text(dir / "preview.hlsl", c.preview_hlsl);
    {
        rapidjson::StringBuffer sb;
        Writer w(sb);
        write_uber(w, c.uber);
        ok = write_text(dir / "uber-layout.json", std::string(sb.GetString()) + "\n") && ok;
    }
    rapidjson::Document d;
    d.Parse(design->c_str());
    const std::string family_id = d.IsObject() ? str(d, "family") : std::string{};
    // Preview-only problems never block the game export; game problems always do.
    const bool game_ok = std::none_of(c.errors.begin(), c.errors.end(),
                                      [](const std::string &e) { return e.rfind("preview:", 0) != 0; });
    rapidjson::StringBuffer sb;
    Writer w(sb);
    w.StartObject();
    write_kv(w, "schema", "resource-shader-design-compose-v1");
    write_kv(w, "design", design_path);
    write_kv(w, "name", d.IsObject() ? str(d, "name") : std::string{});
    write_kv(w, "family", family_id);
    for (const auto &f : library().families)
        if (f.id == family_id)
        {
            write_kv(w, "material_type", f.material_type);
            write_kv(w, "vertex", path_utf8(f.vertex));
        }
    write_kv(w, "reference_abi", abi_path);
    write_kv(w, "pixel", path_utf8(dir / "pixel.hlsl"));
    write_kv(w, "preview", path_utf8(dir / "preview.hlsl"));
    w.Key("textures");
    w.StartArray();
    for (const auto &t : c.textures)
    {
        w.StartObject();
        write_kv(w, "name", t.name);
        write_kv(w, "role", t.role);
        w.Key("slot");
        w.Int(t.slot);
        w.EndObject();
    }
    w.EndArray();
    w.Key("uber_layout");
    write_uber(w, c.uber);
    w.Key("uber_bytes");
    w.Uint(static_cast<unsigned>(c.uber_defaults.size()));
    std::string hex;
    for (auto b : c.uber_defaults)
    {
        char x[3];
        std::snprintf(x, sizeof x, "%02x", b);
        hex += x;
    }
    write_kv(w, "uber_defaults_hex", hex);
    write_kv(w, "topology_hash", hex64(c.topology_hash));
    write_kv(w, "value_hash", hex64(c.value_hash));
    // Export needs a reflected reference; design-build additionally runs abi-plan against it.
    w.Key("export_allowed");
    w.Bool(!abi.empty() && game_ok);
    write_strings(w, "errors", c.errors);
    w.EndObject();
    ok = write_text(dir / "compose.json", std::string(sb.GetString()) + "\n") && ok;
    std::cout << sb.GetString() << "\n";
    if (!ok)
    {
        std::cerr << "Cannot write compose outputs to " << output << "\n";
        return 2;
    }
    return c.errors.empty() ? 0 : 1;
}
} // namespace

int run_shader_design_cli(const std::vector<std::string> &args)
{
    if (!args.empty() && args[0] == "features")
        return print_features();
    if (!args.empty() && args[0] == "families")
        return print_families();
    if (!args.empty() && args[0] == "compose")
        return compose_cli(args);
    std::cerr << "Usage: RUT shader-design features | families | compose DESIGN.json -o NEW_DIR "
                 "[--reference-abi ABI.json]\n";
    return 2;
}
} // namespace rsr::shader_design
