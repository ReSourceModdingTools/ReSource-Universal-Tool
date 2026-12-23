// ReBuild quick presets: data library, harvest and colour temperature.
#include "map_editor_quick_presets.hpp"
#include "foundation/map_parallel.hpp"
#include "foundation/publish_rename.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/core.hpp"
#include "modules/ReBuild/map_bsp_import.hpp"
#include "modules/ReBuild/map_bsp_lump_read.hpp"
#include "formats/map_project_io.hpp"
#include "foundation/map_vpk_source.hpp"
#include "formats/map_material_roles.hpp"
#include "formats/map_trigger_compile.hpp"
#include "formats/map_trigger_designer.hpp"
#include "modules/ReBuild/map_brush_collision.hpp"
#include <chrono>
#include <thread>
#include "rapidjson/document.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <unordered_map>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <cstdio>
#include <utility>
#include <regex>
#include <set>
#include <sstream>
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef GetObject

namespace rsr::map::quick_presets
{
namespace fs = std::filesystem;
namespace
{
std::string number(double v)
{
    if (std::abs(v) < 5e-7)
        v = 0;
    char b[64];
    auto r = std::to_chars(b, b + sizeof b, v);
    return std::string(b, r.ptr);
}
std::string text_of(const rapidjson::Value &v)
{
    if (v.IsString())
        return {v.GetString(), v.GetStringLength()};
    if (v.IsBool())
        return v.GetBool() ? "1" : "0";
    if (v.IsInt64())
        return std::to_string(v.GetInt64());
    if (v.IsUint64())
        return std::to_string(v.GetUint64());
    if (v.IsNumber())
        return number(v.GetDouble());
    return {};
}
std::string member(const rapidjson::Value &o, const char *key)
{
    auto it = o.FindMember(key);
    return it == o.MemberEnd() ? std::string{} : text_of(it->value);
}
bool read_text(const fs::path &path, std::string &text, std::string &error)
{
    std::ifstream f(path, std::ios::binary);
    if (!f)
    {
        error = "Cannot read " + path_text(path);
        return false;
    }
    text.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}
bool write_text(const fs::path &path, const std::string &text, std::string &error)
{
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    auto temp = path;
    temp += L".tmp";
    {
        std::ofstream f(temp, std::ios::binary | std::ios::trunc);
        f << text;
        if (!f)
        {
            error = "Cannot write " + path_text(path);
            return false;
        }
    }
    rsr::publish_rename(temp, path, ec);
    if (ec)
    {
        fs::remove(temp, ec);
        error = "Cannot replace " + path_text(path);
        return false;
    }
    return true;
}
bool parse_object(const rapidjson::Value &o, KeyValues &kv, std::string &error)
{
    if (!o.IsObject())
    {
        error = "Preset entity is not an object";
        return false;
    }
    for (auto &m : o.GetObject())
        kv.emplace_back(std::string(m.name.GetString(), m.name.GetStringLength()), text_of(m.value));
    if (value(kv, "classname").empty())
    {
        error = "Preset entity has no classname";
        return false;
    }
    return true;
}
struct FileData
{
    std::string rail, icon, kind{"entity"}, extras{"{}"};
    std::vector<Preset> presets;
};
std::string compact(const rapidjson::Value &v)
{
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    v.Accept(w);
    return {b.GetString(), b.GetSize()};
}
constexpr const char *entity_kind = "entity";
bool reserved_top(std::string_view k)
{
    return k == "version" || k == "rebuilder" || k == "presets" || k == "kind";
}
std::string write_presets(std::span<const Preset> presets, std::string_view rail, std::string_view icon,
                          std::string_view kind, std::string_view extras);
bool load_file(const fs::path &path, FileData &data, std::string &error)
{
    data = {};
    std::error_code ec;
    if (!fs::exists(path, ec))
        return true;
    std::string text;
    if (!read_text(path, text, error) || !parse(text, path, data.presets, error))
        return false;
    if (!data.presets.empty())
    {
        data.rail = data.presets.front().rail;
        data.icon = data.presets.front().icon;
    }
    rapidjson::Document d;
    d.Parse(text.c_str(), text.size());
    if (auto it = d.FindMember("rebuilder"); it != d.MemberEnd() && it->value.IsObject())
    {
        data.rail = member(it->value, "rail");
        data.icon = member(it->value, "icon");
    }
    if (auto k = member(d, "kind"); !k.empty())
        data.kind = k;
    rapidjson::Document extras;
    extras.SetObject();
    for (auto &m : d.GetObject())
        if (!reserved_top({m.name.GetString(), m.name.GetStringLength()}))
            extras.AddMember(rapidjson::Value(m.name, extras.GetAllocator()),
                             rapidjson::Value(m.value, extras.GetAllocator()), extras.GetAllocator());
    data.extras = compact(extras);
    return true;
}
bool save_file(const fs::path &path, const FileData &data, std::string &error)
{
    return write_text(path, write_presets(data.presets, data.rail, data.icon, data.kind, data.extras), error);
}
fs::path rut_root()
{
    wchar_t p[32768];
    auto n = GetModuleFileNameW(nullptr, p, 32768);
    if (!n || n == 32768)
        return {};
    return fs::path(p).parent_path().parent_path();
}
}

bool iequal(std::string_view a, std::string_view b)
{
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower((unsigned char)x) == std::tolower((unsigned char)y);
           });
}
std::string vec_text(Vec3 v)
{
    return number(v.x) + " " + number(v.y) + " " + number(v.z);
}
std::string value(const KeyValues &kv, std::string_view key)
{
    for (auto &[k, v] : kv)
        if (iequal(k, key))
            return v;
    return {};
}
Vec3 origin_of(const KeyValues &kv)
{
    Vec3 p{};
    std::istringstream s(value(kv, "origin"));
    s.imbue(std::locale::classic());
    if (!(s >> p.x >> p.y >> p.z))
        return {};
    return p;
}
std::vector<std::string> Library::categories() const
{
    std::vector<std::string> out;
    for (auto &p : presets)
        if (std::find(out.begin(), out.end(), p.category) == out.end())
            out.push_back(p.category);
    return out;
}
fs::path directory()
{
    return rut_root() / "modules/ReBuild/res/rebuild/presets";
}
const ZiplineData &zipline_data()
{
    static ZiplineData data;
    static fs::file_time_type stamp{};
    const auto path = directory() / "ziplines.json";
    std::error_code ec;
    const auto time = fs::last_write_time(path, ec);
    if (ec)
    {
        data = {};
        stamp = {};
        return data;
    }
    if (time == stamp)
        return data;
    stamp = time;
    data = {};
    std::string text, error;
    if (!read_text(path, text, error))
        return data;
    rapidjson::Document d;
    d.Parse(text.data(), text.size());
    if (!d.IsObject())
        return data;
    if (auto it = d.FindMember("post_model"); it != d.MemberEnd() && it->value.IsString())
        data.post_model = it->value.GetString();
    if (auto it = d.FindMember("post_height"); it != d.MemberEnd() && it->value.IsNumber())
        data.post_height = it->value.GetDouble();
    if (auto it = d.FindMember("cables"); it != d.MemberEnd() && it->value.IsArray())
        for (auto &v : it->value.GetArray())
            if (v.IsString())
                data.cables.emplace_back(v.GetString());
    return data;
}
std::string file_stem_for(std::string_view category)
{
    std::string s;
    for (char c : category)
    {
        if (std::isalnum((unsigned char)c))
            s += char(std::tolower((unsigned char)c));
        else if (!s.empty() && s.back() != '_')
            s += '_';
    }
    while (!s.empty() && s.back() == '_')
        s.pop_back();
    return s.empty() ? "presets" : s;
}

bool parse(std::string_view json, const fs::path &file, std::vector<Preset> &out, std::string &error)
{
    rapidjson::Document d;
    d.Parse(json.data(), json.size());
    if (d.HasParseError() || !d.IsObject())
    {
        error = path_text(file) + ": not a JSON object";
        return false;
    }
    std::string file_kind = member(d, "kind");
    if (file_kind.empty())
        file_kind = entity_kind;
    auto list = d.FindMember("presets");
    if (list == d.MemberEnd() || !list->value.IsArray())
    {
        error = path_text(file) + ": missing presets array";
        return false;
    }
    std::string rail, icon, fallback;
    for (char c : path_text(file.stem()))
        fallback += c == '_' ? ' ' : c;
    if (!fallback.empty())
        fallback[0] = char(std::toupper((unsigned char)fallback[0]));
    if (auto it = d.FindMember("rebuilder"); it != d.MemberEnd() && it->value.IsObject())
    {
        rail = member(it->value, "rail");
        icon = member(it->value, "icon");
    }
    std::size_t index = 0;
    for (auto &v : list->value.GetArray())
    {
        Preset p;
        p.file = file;
        p.index = index++;
        p.rail = rail;
        if (!v.IsObject())
        {
            error = path_text(file) + ": preset is not an object";
            return false;
        }
        p.name = member(v, "name");
        p.category = member(v, "category");
        p.description = member(v, "description");
        p.icon = member(v, "icon");
        p.source = member(v, "source");
        p.kind = member(v, "kind");
        if (p.kind.empty())
            p.kind = file_kind;
        if (p.icon.empty())
            p.icon = icon;
        if (p.category.empty())
            p.category = fallback;
        if (auto c = v.FindMember("count"); c != v.MemberEnd() && c->value.IsUint64())
            p.count = std::size_t(c->value.GetUint64());
        if (auto m = v.FindMember("maps"); m != v.MemberEnd() && m->value.IsArray())
            for (auto &s : m->value.GetArray())
                p.maps.push_back(text_of(s));
        if (auto e = v.FindMember("entity"); e != v.MemberEnd())
        {
            Member one;
            if (!parse_object(e->value, one.keyvalues, error))
            {
                error = path_text(file) + ": " + error;
                return false;
            }
            one.name = p.name;
            p.entities.push_back(std::move(one));
        }
        else if (auto es = v.FindMember("entities"); es != v.MemberEnd() && es->value.IsArray())
        {
            for (auto &m : es->value.GetArray())
            {
                Member one;
                one.name = m.IsObject() ? member(m, "name") : std::string{};
                auto body = m.IsObject() ? m.FindMember("entity") : m.MemberEnd();
                if (!m.IsObject() || body == m.MemberEnd() || !parse_object(body->value, one.keyvalues, error))
                {
                    error = path_text(file) + ": " + (error.empty() ? "invalid entities row" : error);
                    return false;
                }
                p.entities.push_back(std::move(one));
            }
        }
        if (p.kind != entity_kind)
        {
            p.raw = compact(v);
            out.push_back(std::move(p));
            continue;
        }
        if (p.entities.empty())
        {
            error = path_text(file) + ": preset '" + p.name + "' has no entity";
            return false;
        }
        if (p.name.empty())
            p.name = value(p.entities.front().keyvalues, "classname");
        out.push_back(std::move(p));
    }
    return true;
}

namespace
{
std::string write_presets(std::span<const Preset> presets, std::string_view rail, std::string_view icon,
                          std::string_view kind, std::string_view extras)
{
    rapidjson::StringBuffer b;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> w(b);
    w.SetIndent(' ', 4);
    auto str = [&](std::string_view s) {
        w.String(s.data(), rapidjson::SizeType(s.size()));
    };
    auto object = [&](const KeyValues &kv) {
        w.StartObject();
        std::set<std::string> seen;
        for (auto &[k, v] : kv)
            if (seen.insert(lower(k)).second)
            {
                str(k);
                str(v);
            }
        w.EndObject();
    };
    w.StartObject();
    if (kind == entity_kind)
    {
        w.Key("version");
        w.Int(1);
    }
    else
    {
        w.Key("kind");
        str(kind);
    }
    {
        rapidjson::Document x;
        x.Parse(extras.data(), extras.size());
        if (!x.HasParseError() && x.IsObject())
            for (auto &m : x.GetObject())
                if (!iequal({m.name.GetString(), m.name.GetStringLength()}, "version"))
                {
                    w.Key(m.name.GetString(), m.name.GetStringLength());
                    m.value.Accept(w);
                }
    }
    if (!rail.empty() || !icon.empty())
    {
        w.Key("rebuilder");
        w.StartObject();
        if (!rail.empty())
        {
            w.Key("rail");
            str(rail);
        }
        if (!icon.empty())
        {
            w.Key("icon");
            str(icon);
        }
        w.EndObject();
    }
    w.Key("presets");
    w.StartArray();
    for (auto &p : presets)
    {
        if (p.kind != entity_kind)
        {
            // Other kinds keep their object; name and category follow edits, kind is written when it differs from the
            // file's.
            rapidjson::Document o;
            o.Parse(p.raw.c_str(), p.raw.size());
            if (o.HasParseError() || !o.IsObject())
                o.SetObject();
            auto set = [&](const char *key, std::string_view v) {
                rapidjson::Value text(v.data(), rapidjson::SizeType(v.size()), o.GetAllocator());
                if (auto it = o.FindMember(key); it != o.MemberEnd())
                    it->value = text;
                else
                    o.AddMember(rapidjson::StringRef(key), text, o.GetAllocator());
            };
            set("name", p.name);
            set("category", p.category);
            if (p.kind != kind)
                set("kind", p.kind);
            else
                o.RemoveMember("kind");
            o.Accept(w);
            continue;
        }
        w.StartObject();
        if (kind != entity_kind)
        {
            w.Key("kind");
            str(entity_kind);
        }
        w.Key("name");
        str(p.name);
        w.Key("category");
        str(p.category);
        if (!p.description.empty())
        {
            w.Key("description");
            str(p.description);
        }
        if (!p.icon.empty() && p.icon != icon)
        {
            w.Key("icon");
            str(p.icon);
        }
        if (!p.source.empty())
        {
            w.Key("source");
            str(p.source);
        }
        if (p.count)
        {
            w.Key("count");
            w.Uint64(p.count);
        }
        if (!p.maps.empty())
        {
            w.Key("maps");
            w.StartArray();
            for (auto &m : p.maps)
                str(m);
            w.EndArray();
        }
        if (p.entities.size() == 1)
        {
            w.Key("entity");
            object(p.entities.front().keyvalues);
        }
        else
        {
            w.Key("entities");
            w.StartArray();
            for (auto &m : p.entities)
            {
                w.StartObject();
                w.Key("name");
                str(m.name);
                w.Key("entity");
                object(m.keyvalues);
                w.EndObject();
            }
            w.EndArray();
        }
        w.EndObject();
    }
    w.EndArray();
    w.EndObject();
    return std::string(b.GetString(), b.GetSize()) + "\n";
}
}
std::string serialize(std::span<const Preset> presets, std::string_view rail, std::string_view icon)
{
    // One kind for the whole file when all presets share it; otherwise per preset.
    std::string_view kind = presets.empty() ? std::string_view(entity_kind) : std::string_view(presets.front().kind);
    for (auto &p : presets)
        if (p.kind != kind)
        {
            kind = entity_kind;
            break;
        }
    return write_presets(presets, rail, icon, kind, "{}");
}

Library load(const fs::path &dir)
{
    Library lib;
    lib.directory = dir;
    std::error_code ec;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    {
        auto &p = it->path();
        if (_wcsicmp(p.extension().c_str(), L".json") || p.filename().wstring().starts_with(L"_"))
            continue;
        files.push_back(p);
    }
    std::sort(files.begin(), files.end());
    for (auto &f : files)
    {
        std::string text, error;
        if (!read_text(f, text, error) || !parse(text, f, lib.presets, error))
            lib.errors.push_back(error);
    }
    return lib;
}

bool add(Preset preset, const fs::path &dir, std::string &error)
{
    // Entity presets carry their members; other kinds carry their JSON object (raw).
    if ((preset.kind == entity_kind ? preset.entities.empty() : preset.raw.empty()) || preset.name.empty() ||
        preset.category.empty())
    {
        error = "A preset needs a name, a category and content";
        return false;
    }
    auto path = dir / (file_stem_for(preset.category) + ".json");
    FileData data;
    if (!load_file(path, data, error))
        return false;
    if (data.rail.empty())
        data.rail = preset.rail;
    if (data.icon.empty())
        data.icon = preset.icon;
    data.presets.push_back(std::move(preset));
    return save_file(path, data, error);
}
namespace
{
bool edit(const Preset &preset, std::string &error, auto &&change)
{
    FileData data;
    if (!load_file(preset.file, data, error))
        return false;
    if (preset.index >= data.presets.size() || data.presets[preset.index].name != preset.name)
    {
        error = "Preset file changed on disk. Reload presets.";
        return false;
    }
    change(data.presets);
    return save_file(preset.file, data, error);
}
}
bool rename(const Preset &preset, std::string name, std::string &error)
{
    if (name.empty())
    {
        error = "Name is empty";
        return false;
    }
    return edit(preset, error, [&](std::vector<Preset> &list) { list[preset.index].name = std::move(name); });
}
bool remove(const Preset &preset, std::string &error)
{
    return edit(preset, error,
                [&](std::vector<Preset> &list) { list.erase(list.begin() + std::ptrdiff_t(preset.index)); });
}
bool export_file(std::span<const Preset> presets, const fs::path &path, std::string &error)
{
    return write_text(path, serialize(presets), error);
}
bool import_file(const fs::path &source, const fs::path &dir, std::size_t &count, std::string &error)
{
    std::string text;
    std::vector<Preset> list;
    if (!read_text(source, text, error) || !parse(text, source, list, error))
        return false;
    std::map<std::string, std::vector<Preset>> by_file;
    for (auto &p : list)
        by_file[file_stem_for(p.category)].push_back(std::move(p));
    count = 0;
    for (auto &[stem, presets] : by_file)
    {
        auto path = dir / (stem + ".json");
        FileData data;
        if (!load_file(path, data, error))
            return false;
        for (auto &p : presets)
        {
            p.icon = p.icon == data.icon ? std::string{} : p.icon;
            data.presets.push_back(std::move(p));
            ++count;
        }
        if (!save_file(path, data, error))
            return false;
    }
    return true;
}

Preset from_entities(const Document &doc, std::span<const ObjectId> ids, std::string name, std::string category)
{
    Preset p;
    p.name = std::move(name);
    p.category = std::move(category);
    p.source = "user";
    std::vector<const Entity *> picked;
    for (auto &e : doc.entities)
        if (std::find(ids.begin(), ids.end(), e.id) != ids.end() && e.brushes.empty() &&
            !rb_is_world_class_s3(e.property("classname")) && !e.property("classname").empty())
            picked.push_back(&e);
    if (picked.empty())
        return p;
    Vec3 low = picked.front()->origin(), high = low;
    for (auto *e : picked)
    {
        auto o = e->origin();
        low = {std::min(low.x, o.x), std::min(low.y, o.y), std::min(low.z, o.z)};
        high = {std::max(high.x, o.x), std::max(high.y, o.y), std::max(high.z, o.z)};
    }
    const Vec3 anchor = (low + high) * .5;
    for (auto *e : picked)
    {
        Member m;
        m.name = e->property("targetname");
        if (m.name.empty())
            m.name = e->property("classname");
        for (auto &[k, v] : e->properties)
        {
            if (k.starts_with("_resource_import"))
                continue;
            if (iequal(k, "origin"))
            {
                if (picked.size() == 1)
                    continue;
                auto o = e->origin() - anchor;
                m.keyvalues.emplace_back("origin", vec_text(o));
            }
            else
                m.keyvalues.emplace_back(k, v);
        }
        p.entities.push_back(std::move(m));
    }
    return p;
}

// ---------------------------------------------------------------- harvest
bool Harvest::begin(const fs::path &d, std::string &error)
{
    *this = {};
    dir = d;
    std::string text;
    if (!read_text(dir / "_harvest.json", text, error))
        return false;
    rapidjson::Document j;
    j.Parse(text.c_str(), text.size());
    if (j.HasParseError() || !j.IsObject())
    {
        error = "_harvest.json is not a JSON object";
        return false;
    }
    auto strings = [&](const rapidjson::Value &o, const char *key, std::vector<std::string> &out) {
        if (auto it = o.FindMember(key); it != o.MemberEnd() && it->value.IsArray())
            for (auto &s : it->value.GetArray())
                out.push_back(text_of(s));
    };
    if (auto it = j.FindMember("coverage"); it != j.MemberEnd() && it->value.IsNumber())
        coverage = it->value.GetDouble();
    if (auto it = j.FindMember("max_name_words"); it != j.MemberEnd() && it->value.IsUint())
        max_name_words = it->value.GetUint();
    if (auto it = j.FindMember("name_keys"); it != j.MemberEnd() && it->value.IsArray())
        for (auto &k : it->value.GetArray())
        {
            if (!k.IsObject())
                continue;
            NameKey n{member(k, "key"), member(k, "type"), member(k, "unit")};
            if (auto c = k.FindMember("component"); c != k.MemberEnd() && c->value.IsInt())
                n.component = c->value.GetInt();
            strings(k, "words", n.words);
            if (!n.key.empty() && !n.type.empty())
                name_keys.push_back(std::move(n));
        }
    if (auto it = j.FindMember("color_words"); it != j.MemberEnd() && it->value.IsObject())
    {
        auto &c = it->value;
        auto list = [&](const char *key, std::vector<HueWord> &out) {
            if (auto l = c.FindMember(key); l != c.MemberEnd() && l->value.IsArray())
                for (auto &e : l->value.GetArray())
                    if (e.IsArray() && e.Size() == 2 && e[0].IsNumber())
                        out.push_back({e[0].GetDouble(), text_of(e[1])});
        };
        list("hues", hue_words);
        list("whites", white_words);
        if (auto v = c.FindMember("white_saturation"); v != c.MemberEnd() && v->value.IsNumber())
            white_saturation = v->value.GetDouble();
        if (auto v = c.FindMember("dark_value"); v != c.MemberEnd() && v->value.IsNumber())
            dark_value = v->value.GetDouble();
        dark_word = member(c, "dark");
    }
    strings(j, "instance_keys", instance_keys);
    strings(j, "instance_key_prefixes", instance_prefixes);
    strings(j, "modal_keys", modal_keys);
    if (auto it = j.FindMember("categories"); it != j.MemberEnd() && it->value.IsArray())
        for (auto &c : it->value.GetArray())
        {
            if (!c.IsObject())
                continue;
            HarvestRule r{member(c, "file"), member(c, "category"), member(c, "rail"),
                          member(c, "icon"), member(c, "native"),   {}};
            strings(c, "classnames", r.classnames);
            if (r.file.empty())
                r.file = file_stem_for(r.category);
            rules.push_back(std::move(r));
        }
    if (rules.empty())
    {
        error = "_harvest.json defines no categories";
        return false;
    }
    if (!(coverage > 0 && coverage <= 1))
    {
        error = "_harvest.json coverage must be in (0,1]";
        return false;
    }
    return true;
}
int Harvest::rule_of(std::string_view classname) const
{
    const auto *schema = rb_find_entity_s3(classname);
    for (std::size_t i = 0; i < rules.size(); ++i)
    {
        auto &r = rules[i];
        for (auto &c : r.classnames)
            if (iequal(c, classname))
                return int(i);
        if (schema && !r.native.empty() && std::regex_search(std::string(schema->native_class), std::regex(r.native)))
            return int(i);
    }
    return -1;
}
bool Harvest::instance_key(std::string_view key) const
{
    for (auto &k : instance_keys)
        if (iequal(k, key))
            return true;
    for (auto &p : instance_prefixes)
        if (key.size() >= p.size() && iequal(key.substr(0, p.size()), p))
            return true;
    return false;
}
void Harvest::add(std::string map, const Document &doc)
{
    const auto index = maps.size();
    maps.push_back(std::move(map));
    std::map<std::string, int> cache;
    std::map<std::string, std::map<std::string, std::string>> declared; // classname -> key -> declaring class
    for (auto &e : doc.entities)
    {
        const auto cls = e.property("classname");
        if (cls.empty())
            continue;
        // Keys real maps set, per declaring class: the designer-facing keys of the schema.
        auto [d, first] = declared.try_emplace(cls);
        if (first)
            if (auto *sc = rb_find_entity_s3(cls))
                for (auto &f : sc->fields)
                    if (f.is_key())
                        d->second.try_emplace(lower(std::string(f.name)), std::string(f.declared_by));
        for (auto &[k, v] : e.properties)
            if (auto f = d->second.find(lower(k)); f != d->second.end())
                designer_keys.insert(f->first + '\x1f' + f->second);
        if (rb_is_world_class_s3(cls) || !e.brushes.empty() || e.property("model").starts_with("*"))
            continue;
        auto [it, fresh] = cache.try_emplace(cls, 0);
        if (fresh)
            it->second = rule_of(cls);
        if (it->second < 0)
            continue;
        auto slot = std::find_if(classes.begin(), classes.end(), [&](auto &c) { return c.first == cls; });
        if (slot == classes.end())
        {
            classes.emplace_back(cls, std::vector<Instance>{});
            slot = classes.end() - 1;
        }
        slot->second.push_back({index, e.properties});
        ++entities;
    }
    // Zipline posts: each anchor hangs above a static prop; write() takes the model found most
    // often as the post and the median anchor height above it.
    std::vector<std::pair<Vec3, std::string>> props;
    std::vector<Vec3> anchors;
    for (auto &e : doc.entities)
    {
        const auto c = e.property("classname");
        if (rb_class_is_s3("static_prop", c))
        {
            auto m = e.property("model");
            if (!m.empty())
                props.emplace_back(e.origin(), std::move(m));
        }
        else if (rb_class_is_s3("zipline", c))
        {
            anchors.push_back(e.origin());
            if (auto m = e.property("Material"); !m.empty())
                cables.insert(std::move(m));
        }
    }
    for (auto a : anchors)
    {
        double best = std::numeric_limits<double>::infinity();
        const std::pair<Vec3, std::string> *below = nullptr;
        for (auto &p : props)
        {
            if (p.first.z > a.z)
                continue;
            const double dx = p.first.x - a.x, dy = p.first.y - a.y, d = dx * dx + dy * dy;
            if (d < best)
            {
                best = d;
                below = &p;
            }
        }
        if (below)
            posts.push_back({below->second, a.z - below->first.z});
    }
}
namespace
{
std::vector<std::string> words_of(std::string_view text)
{
    std::vector<std::string> out;
    std::string w;
    for (char c : text)
    {
        if (std::isalnum((unsigned char)c))
            w += char(std::tolower((unsigned char)c));
        else if (!w.empty())
            out.push_back(std::exchange(w, {}));
    }
    if (!w.empty())
        out.push_back(w);
    return out;
}
std::string join_name(const std::vector<std::string> &words)
{
    std::string n;
    for (auto &w : words)
        if (!w.empty())
            n += (n.empty() ? "" : " ") + w;
    if (!n.empty())
        n[0] = char(std::toupper((unsigned char)n[0]));
    return n;
}
// Class name words minus the words the category already says ("light_spot" in Lights is "Spot").
std::vector<std::string> class_word_list(std::string_view classname, std::string_view category,
                                         const std::set<std::string> &shared = {})
{
    auto said = words_of(category);
    said.insert(said.end(), shared.begin(), shared.end());
    for (std::size_t i = 0, n = said.size(); i < n; ++i)
        if (said[i].size() > 1 && said[i].back() == 's')
            said.push_back(said[i].substr(0, said[i].size() - 1));
    std::vector<std::string> out;
    for (auto &w : words_of(classname))
        if (std::find(said.begin(), said.end(), w) == said.end())
            out.push_back(w);
    return out;
}
std::vector<double> numbers_of(std::string_view v)
{
    std::vector<double> out;
    std::istringstream s{std::string(v)};
    s.imbue(std::locale::classic());
    for (double x; s >> x;)
        out.push_back(x);
    return out;
}
std::string short_number(double v)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.4g", v);
    return b;
}
std::string color_word(const Harvest &h, std::array<double, 3> rgb)
{
    const double hi = std::max({rgb[0], rgb[1], rgb[2]}), lo = std::min({rgb[0], rgb[1], rgb[2]});
    if (hi <= h.dark_value)
        return h.dark_word;
    auto pick = [](const std::vector<Harvest::HueWord> &table, double at) {
        for (auto &w : table)
            if (at <= w.hue)
                return w.word;
        return table.empty() ? std::string{} : table.back().word;
    };
    if (hi <= 0 || (hi - lo) / hi <= h.white_saturation)
        return pick(h.white_words, srgb_to_kelvin(rgb));
    const double d = hi - lo;
    double hue = hi == rgb[0]   ? std::fmod((rgb[1] - rgb[2]) / d, 6.)
                 : hi == rgb[1] ? (rgb[2] - rgb[0]) / d + 2
                                : (rgb[0] - rgb[1]) / d + 4;
    hue *= 60;
    if (hue < 0)
        hue += 360;
    return pick(h.hue_words, hue);
}
// What the user sees of a configuration: numbers by value (".1" == "0.1"), keys by
// lower-case name, and keys holding the schema default the same as keys left out.
KeyValues seen_values(std::string_view cls, const KeyValues &kv)
{
    std::map<std::string, std::string> defaults;
    if (auto *sc = rb_find_entity_s3(cls))
        for (auto &f : sc->fields)
            if (f.is_key() && f.default_value)
                defaults.try_emplace(lower(std::string(f.name)), std::string(*f.default_value));
    auto norm = [](std::string_view v) {
        std::istringstream s{std::string(v)};
        s.imbue(std::locale::classic());
        std::string out, token;
        while (s >> token)
        {
            double x{};
            auto r = std::from_chars(token.data(), token.data() + token.size(), x);
            if (r.ec != std::errc{} || r.ptr != token.data() + token.size())
                return std::string(v);
            out += (out.empty() ? "" : " ") + number(x);
        }
        return out;
    };
    KeyValues out;
    for (auto &[k, v] : kv)
    {
        auto key = lower(k);
        auto val = norm(v);
        if (auto d = defaults.find(key); d != defaults.end() && norm(d->second) == val)
            continue;
        out.emplace_back(std::move(key), std::move(val));
    }
    std::sort(out.begin(), out.end());
    return out;
}
// Preset names: the class words plus 1 word per distinguishing key (name_keys order, then
// schema colour fields), at most _harvest.json max_name_words words; a key is used only when it tells presets apart.
std::vector<std::string> preset_names(const Harvest &h, const std::string &cls, const std::string &category,
                                      const std::set<std::string> &shared,
                                      const std::vector<const KeyValues *> &configs)
{
    auto keys = h.name_keys;
    if (auto *sc = rb_find_entity_s3(cls))
        for (auto &f : sc->fields)
            if (f.is_key() && f.type == S3FieldType::Color &&
                std::none_of(keys.begin(), keys.end(), [&](auto &k) { return iequal(k.key, f.name); }))
                keys.push_back({std::string(f.name), "color"});
    const auto base = class_word_list(cls, category, shared);
    const auto fits = [&](const std::vector<std::string> &w) {
        return !h.max_name_words || w.size() + base.size() < h.max_name_words;
    };
    std::vector<std::vector<std::string>> words(configs.size());
    auto distinct = [&](const std::vector<std::string> *extra) {
        std::set<std::string> seen;
        for (std::size_t i = 0; i < configs.size(); ++i)
        {
            auto w = words[i];
            if (extra && !(*extra)[i].empty() && fits(w))
                w.push_back((*extra)[i]);
            seen.insert(join_name(w));
        }
        return seen.size();
    };
    for (auto &k : keys)
    {
        if (distinct(nullptr) == configs.size())
            break;
        std::vector<double> values;
        auto number = [&](const KeyValues &kv) -> std::optional<double> {
            auto n = numbers_of(value(kv, k.key));
            const auto at = std::size_t(std::max(k.component, 0));
            return at < n.size() ? std::optional(n[at]) : std::nullopt;
        };
        for (auto *kv : configs)
            if (auto n = number(*kv))
                values.push_back(*n);
        std::sort(values.begin(), values.end());
        const double median = values.empty() ? 0 : values[values.size() / 2];
        std::vector<std::string> rendered(configs.size());
        for (std::size_t i = 0; i < configs.size(); ++i)
        {
            auto &kv = *configs[i];
            if (k.type == "color")
            {
                auto n = numbers_of(value(kv, k.key));
                if (n.size() >= 3)
                    rendered[i] = color_word(h, {std::clamp(n[0] / 255, 0., 1.), std::clamp(n[1] / 255, 0., 1.),
                                                 std::clamp(n[2] / 255, 0., 1.)});
            }
            else if (auto n = number(kv))
            {
                if (k.type == "number")
                    rendered[i] = short_number(*n) + k.unit;
                else if (k.type == "relative" && k.words.size() == 2 && *n != median)
                    rendered[i] = k.words[*n < median ? 0 : 1];
                else if (k.type == "flag" && k.words.size() == 2)
                    rendered[i] = k.words[*n != 0 ? 1 : 0];
            }
            for (auto &w : words[i])
                if (w == rendered[i])
                    rendered[i].clear();
        }
        if (distinct(&rendered) <= distinct(nullptr))
            continue;
        for (std::size_t i = 0; i < configs.size(); ++i)
            if (!rendered[i].empty() && fits(words[i]))
                words[i].push_back(rendered[i]);
    }
    std::vector<std::vector<std::string>> full(configs.size());
    for (std::size_t i = 0; i < configs.size(); ++i)
    {
        auto &w = words[i];
        auto &all = full[i];
        if (!w.empty())
            all.push_back(w.front());
        all.insert(all.end(), base.begin(), base.end());
        if (w.size() > 1)
            all.insert(all.end(), w.begin() + 1, w.end());
        if (all.empty())
            all = words_of(cls);
    }
    std::vector<std::string> out;
    for (auto &w : full)
        out.push_back(join_name(w));
    return out;
}
std::string class_words(std::string_view classname, std::string_view category, const std::set<std::string> &shared)
{
    auto w = class_word_list(classname, category, shared);
    return join_name(w.empty() ? words_of(classname) : w);
}
}
bool Harvest::write(HarvestReport &report, std::string &error)
{
    report = {};
    report.entities = entities;
    std::vector<std::string> sorted_maps = maps;
    std::sort(sorted_maps.begin(), sorted_maps.end());
    std::vector<std::vector<Preset>> fresh(rules.size());
    std::set<std::string> seen_classes;
    // Words every class of a category shares ("info" in info_spawnpoint_*) say nothing in its names.
    std::vector<std::set<std::string>> shared(rules.size());
    {
        std::vector<bool> first(rules.size(), true);
        auto take = [&](std::string_view cls, int r) {
            if (r < 0)
                return;
            const auto w = words_of(cls);
            std::set<std::string> mine(w.begin(), w.end());
            if (first[r])
            {
                shared[r] = std::move(mine);
                first[r] = false;
                return;
            }
            std::erase_if(shared[r], [&](const std::string &x) { return !mine.contains(x); });
        };
        for (auto &[cls, list] : classes)
            take(cls, rule_of(cls));
        for (auto &cls : rb_entity_schema_s3())
            take(cls.classname, rule_of(cls.classname));
    }
    for (auto &[cls, list] : classes)
    {
        seen_classes.insert(lower(cls));
        const int rule = rule_of(cls);
        struct Cluster
        {
            std::size_t count{};
            std::set<std::size_t> maps;
            KeyValues kv;
            std::map<std::string, std::map<std::string, std::size_t>> modal;
            std::size_t first{};
        };
        std::map<std::string, Cluster> clusters;
        for (std::size_t i = 0; i < list.size(); ++i)
        {
            auto &inst = list[i];
            KeyValues config;
            for (auto &[k, v] : inst.keyvalues)
                if (!instance_key(k) && !iequal(k, "classname"))
                    config.emplace_back(k, v);
            std::string key;
            for (auto &[k, v] : seen_values(cls, config))
            {
                key += k;
                key += '\x1f';
                key += v;
                key += '\x1e';
            }
            auto [c, made] = clusters.try_emplace(key);
            if (made)
            {
                c->second.kv = std::move(config);
                c->second.first = i;
            }
            ++c->second.count;
            c->second.maps.insert(inst.map);
            for (auto &m : modal_keys)
            {
                auto v = value(inst.keyvalues, m);
                if (!v.empty())
                    ++c->second.modal[m][v];
            }
        }
        std::vector<Cluster *> order;
        for (auto &[k, c] : clusters)
            order.push_back(&c);
        std::sort(order.begin(), order.end(),
                  [](auto *a, auto *b) { return a->count != b->count ? a->count > b->count : a->first < b->first; });
        std::vector<Cluster *> emitted;
        std::size_t covered = 0;
        for (auto *c : order)
        {
            if (!emitted.empty() && double(covered) >= coverage * double(list.size()))
                break;
            emitted.push_back(c);
            covered += c->count;
        }
        std::vector<const KeyValues *> configs;
        for (auto *c : emitted)
            configs.push_back(&c->kv);
        const auto names = preset_names(*this, cls, rules[rule].category, shared[rule], configs);
        // Presets the name cannot tell apart look the same to the user: keep the most used, add up the uses.
        std::map<std::string, std::pair<std::size_t, std::set<std::size_t>>> by_name; // name -> preset index, maps
        auto uses = [&](std::size_t count, std::size_t in) {
            return "Used " + std::to_string(count) + " times in " + std::to_string(in) + " of " +
                   std::to_string(maps.size()) + " maps";
        };
        for (std::size_t ci = 0; ci < emitted.size(); ++ci)
        {
            auto *c = emitted[ci];
            if (auto it = by_name.find(names[ci]); it != by_name.end())
            {
                auto &keep = fresh[rule][it->second.first];
                it->second.second.insert(c->maps.begin(), c->maps.end());
                keep.count += c->count;
                keep.description = uses(keep.count, it->second.second.size());
                continue;
            }
            by_name.emplace(names[ci], std::pair{fresh[rule].size(), c->maps});
            Preset p;
            p.category = rules[rule].category;
            p.icon = rules[rule].icon;
            p.source = "harvest";
            p.maps = sorted_maps;
            p.count = c->count;
            p.name = names[ci];
            p.description = uses(c->count, c->maps.size());
            Member m;
            m.name = cls;
            m.keyvalues.emplace_back("classname", cls);
            for (auto &[key, counts] : c->modal)
            {
                auto best = std::max_element(counts.begin(), counts.end(),
                                             [](auto &a, auto &b) { return a.second < b.second; });
                m.keyvalues.emplace_back(key, best->first);
            }
            for (auto &kv : c->kv)
                m.keyvalues.push_back(kv);
            p.entities.push_back(std::move(m));
            fresh[rule].push_back(std::move(p));
        }
        report.lines.push_back(cls + ": " + std::to_string(list.size()) + " entities, " +
                               std::to_string(clusters.size()) + " configurations, " + std::to_string(emitted.size()) +
                               " presets cover " + std::to_string(covered));
    }
    // Matched schema classes the maps never use: declared key defaults.
    for (auto &cls : rb_entity_schema_s3())
    {
        if (seen_classes.contains(lower(std::string(cls.classname))))
            continue;
        const int rule = rule_of(cls.classname);
        if (rule < 0)
            continue;
        Preset p;
        p.category = rules[rule].category;
        p.icon = rules[rule].icon;
        p.source = "schema";
        p.name = class_words(cls.classname, p.category, shared[rule]);
        p.description = std::string(rb_entity_description_s3(cls.classname));
        Member m;
        m.name = p.name;
        m.keyvalues.emplace_back("classname", std::string(cls.classname));
        std::set<std::string> names;
        // Only keys real maps set for that declaring class; the rest is runtime state the engine fills.
        for (auto &f : cls.fields)
        {
            if (!f.is_key() || !f.default_value || instance_key(f.name) ||
                !designer_keys.contains(lower(std::string(f.name)) + '\x1f' + std::string(f.declared_by)) ||
                !names.insert(lower(std::string(f.name))).second)
                continue;
            m.keyvalues.emplace_back(std::string(f.name), std::string(*f.default_value));
        }
        p.entities.push_back(std::move(m));
        fresh[rule].push_back(std::move(p));
    }
    for (std::size_t r = 0; r < rules.size(); ++r)
    {
        auto path = dir / (rules[r].file + ".json");
        FileData data;
        if (!load_file(path, data, error))
            return false;
        std::erase_if(data.presets, [&](const Preset &p) {
            if (p.category != rules[r].category)
                return false;
            if (p.source == "schema")
                return true;
            auto m = p.maps;
            std::sort(m.begin(), m.end());
            return p.source == "harvest" && m == sorted_maps;
        });
        data.rail = rules[r].rail;
        data.icon = rules[r].icon;
        report.presets += fresh[r].size();
        for (auto &p : fresh[r])
            data.presets.push_back(std::move(p));
        if (!save_file(path, data, error))
            return false;
        ++report.files;
    }
    if (!posts.empty() || !cables.empty())
    {
        // Other cables (grapple, plain cable) live in the same material folder as the zipline
        // cables; the game's scripts name them.
        std::set<std::string> folders;
        for (auto &c : cables)
            if (const auto slash = c.rfind('/'); slash != std::string::npos)
                folders.insert(c.substr(0, slash + 1));
        for (auto &root : game_roots)
        {
            std::error_code ec;
            for (fs::recursive_directory_iterator it(root / "platform" / "scripts", ec), end; !ec && it != end;
                 it.increment(ec))
            {
                if (!it->is_regular_file(ec))
                    continue;
                std::string text;
                if (!read_text(it->path(), text, error))
                {
                    error.clear();
                    continue;
                }
                for (auto &folder : folders)
                    for (std::size_t at = text.find(folder); at != std::string::npos; at = text.find(folder, at + 1))
                    {
                        std::size_t stop = at + folder.size();
                        while (stop < text.size() &&
                               (std::isalnum(static_cast<unsigned char>(text[stop])) || text[stop] == '_'))
                            ++stop;
                        if (text.compare(stop, 4, ".vmt") == 0 && stop > at + folder.size() &&
                            (at == 0 || !std::isalnum(static_cast<unsigned char>(text[at - 1]))))
                            cables.insert(text.substr(at, stop + 4 - at));
                    }
            }
        }
        // A cable is offered only when the installed game holds its material (the material library the tiles and
        // the editor resolve through, matched by logical name in any name form); script text also names materials
        // the game no longer ships. Without a game install there is nothing to check against: all are kept.
        if (const auto packages = map_editor_detail::preset_pool::installed_packages(environment_game_folder(), false);
            !packages.empty() && !cables.empty())
        {
            map_library_scan(packages); // no-op when the editor already scans this list
            while (map_library_scanning())
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            for (auto it = cables.begin(); it != cables.end();)
            {
                fs::path package;
                std::string asset;
                if (map_library_material(*it, package, asset))
                    ++it;
                else
                {
                    report.lines.push_back("ziplines: cable " + *it + " is not in the installed game, left out");
                    it = cables.erase(it);
                }
            }
        }
        std::map<std::string, std::size_t> votes;
        for (auto &p : posts)
            ++votes[p.model];
        std::string model;
        std::size_t top = 0;
        for (auto &[m, n] : votes)
            if (n > top)
            {
                top = n;
                model = m;
            }
        std::vector<double> heights;
        for (auto &p : posts)
            if (p.model == model)
                heights.push_back(p.height);
        std::sort(heights.begin(), heights.end());
        rapidjson::Document x;
        x.SetObject();
        auto &al = x.GetAllocator();
        if (!heights.empty())
        {
            x.AddMember("post_model", rapidjson::Value(model.c_str(), al), al);
            x.AddMember("post_height", heights[heights.size() / 2], al);
            x.AddMember("post_samples", rapidjson::Value(std::uint64_t(heights.size())), al);
        }
        rapidjson::Value list(rapidjson::kArrayType);
        for (auto &c : cables)
            list.PushBack(rapidjson::Value(c.c_str(), al), al);
        x.AddMember("cables", list, al);
        FileData data;
        data.kind = "zipline";
        data.extras = compact(x);
        if (!save_file(dir / "ziplines.json", data, error))
            return false;
        report.lines.push_back("ziplines: post " + model + " at " +
                               (heights.empty() ? std::string("?") : number(heights[heights.size() / 2])) + " from " +
                               std::to_string(heights.size()) + " anchors, " + std::to_string(cables.size()) +
                               " cables");
        ++report.files;
    }
    return true;
}

#include "map_assembly_harvest.inl"

int run_cli(const std::vector<std::string> &args)
{
    fs::path out = directory();
    double coverage = 0;
    std::vector<fs::path> inputs;
    // --assemblies PATH: also write multi-part assemblies (map_assembly_harvest.inl); --assemblies-only skips presets.
    fs::path assemblies;
    bool assemblies_only = false;
    assembly_harvest::Collector parts;
    parts.coverage = 0.5;
    parts.tolerance = 1;
    parts.angle_tolerance = 1;
    std::optional<std::regex> map_filter;
    auto fraction = [](const std::string &name, const std::string &text, bool unit) {
        double v{};
        const auto r = std::from_chars(text.data(), text.data() + text.size(), v);
        if (r.ec != std::errc{} || r.ptr != text.data() + text.size() || !(v > 0) || (unit && v > 1))
            throw Error(name + (unit ? " must be a number in (0,1], got '" : " must be a positive number, got '") +
                        text + "'");
        return v;
    };
    for (std::size_t i = 1; i < args.size(); ++i)
    {
        auto &a = args[i];
        auto next = [&] {
            if (i + 1 >= args.size())
                throw Error(a + " needs a value");
            return args[++i];
        };
        if (a == "--out")
            out = path_utf8(next());
        else if (a == "--coverage")
        {
            // Same contract as _harvest.json: a fraction in (0,1]; a malformed value fails with a clear message.
            const auto text = next();
            const auto r = std::from_chars(text.data(), text.data() + text.size(), coverage);
            if (r.ec != std::errc{} || r.ptr != text.data() + text.size() || !(coverage > 0 && coverage <= 1))
                throw Error("--coverage must be a number in (0,1], got '" + text + "'");
        }
        else if (a == "--assemblies")
            assemblies = path_utf8(next());
        else if (a == "--assemblies-only")
            assemblies_only = true;
        else if (a == "--assembly-coverage")
            parts.coverage = fraction(a, next(), true);
        else if (a == "--assembly-tolerance")
            parts.tolerance = fraction(a, next(), false);
        else if (a == "--assembly-angle-tolerance")
            parts.angle_tolerance = fraction(a, next(), false);
        else if (a == "--map-filter")
            map_filter.emplace(next(), std::regex::ECMAScript | std::regex::icase);
        else if (a == "--game")
        {
            std::string error;
            for (auto &vpk : list_retail_apex_maps_at(path_utf8(next()), error))
                if (!map_filter || std::regex_search(vpk.map, *map_filter))
                    inputs.push_back(vpk.dir_vpk);
            if (!error.empty())
                throw Error(error);
        }
        else
            inputs.push_back(path_utf8(a));
    }
    if (inputs.empty())
    {
        std::cerr << "usage: map-harvest-presets MAP... [--game DIR] [--map-filter REGEX] [--out DIR] [--coverage F]\n"
                     "       [--assemblies FILE [--assemblies-only] [--assembly-coverage F] [--assembly-tolerance U]\n"
                     "        [--assembly-angle-tolerance DEG]]\n"
                     "  --map-filter applies to the maps --game lists (give it before --game).\n"
                     "  MAP: .bsp (Titanfall 2 or Apex S3 with .ent partitions), retail map .vpk, .rmap or .map\n"
                     "  Rules: OUT/_harvest.json. Writes OUT/<category file>.json.\n";
        return 2;
    }
    if (assemblies_only && assemblies.empty())
        throw Error("--assemblies-only needs --assemblies FILE");
    Harvest h;
    std::string error;
    if (!assemblies_only && !h.begin(out, error))
        throw Error(error);
    if (coverage > 0)
        h.coverage = coverage;
    // Maps are extracted and parsed in parallel (each into its own slot), then consumed in input order.
    struct Loaded
    {
        fs::path input;
        Document doc;
        std::vector<assembly_harvest::Box> bounds;
        std::string error;
    };
    std::vector<Loaded> loaded(inputs.size());
    map_parallel_for(inputs.size(), {}, [&](std::size_t at) {
        auto &l = loaded[at];
        auto input = fs::path(inputs[at]);
        std::string err;
        if (is_map_vpk_path(input))
        {
            RetailMapVpk vpk;
            fs::path bsp;
            if (!resolve_retail_map_vpk(input, vpk, err) || !extract_retail_map_vpk(vpk, bsp, err))
            {
                l.error = path_text(input) + ": " + err;
                return;
            }
            input = bsp;
        }
        l.input = input;
        if (is_apex_s3_bsp(input))
        {
            // Both harvests read entities only: skip the geometry import.
            if (!load_apex_s3_bsp_entities(input, l.doc, err))
                l.error = path_text(input) + ": " + err;
        }
        else if (has_rbsp_header(input))
        {
            BspImportReport imported;
            if (!load_titanfall2_bsp(input, l.doc, imported, err))
                l.error = path_text(input) + ": " + err;
        }
        else
        {
            std::string text;
            if (!read_text(input, text, err))
                l.error = err;
            else if (!(_wcsicmp(input.extension().c_str(), L".rmap") == 0 ? parse_project(text, l.doc, err)
                                                                           : map::parse(text, l.doc, err)))
                l.error = path_text(input) + ": " + err;
        }
        if (l.error.empty() && !assemblies.empty())
            l.bounds = assembly_harvest::model_bounds(input);
    });
    for (std::size_t at = 0; at < inputs.size(); ++at)
    {
        auto input = fs::path(inputs[at]);
        for (auto p = input.parent_path(); !p.empty() && p != p.root_path(); p = p.parent_path())
        {
            std::error_code ec;
            if (fs::is_directory(p / "platform" / "scripts", ec))
            {
                h.game_roots.insert(p);
                break;
            }
        }
        auto &l = loaded[at];
        if (!l.error.empty())
            throw Error(l.error);
        input = l.input;
        const auto &doc = l.doc;
        if (!assemblies.empty())
            parts.add(path_text(input.stem()), doc, l.bounds);
        if (assemblies_only)
        {
            std::cout << path_text(input.stem()) << ": " << doc.entities.size() << " entities" << std::endl;
            continue;
        }
        const auto before = h.entities;
        h.add(path_text(input.stem()), doc);
        std::cout << path_text(input.stem()) << ": " << (h.entities - before) << " matched entities\n";
    }
    if (!assemblies.empty())
    {
        std::size_t count = 0;
        if (!parts.write(assemblies, count, error))
            throw Error(error);
        std::cout << count << " assemblies in " << path_text(assemblies) << "\n";
        if (assemblies_only)
            return 0;
    }
    HarvestReport report;
    if (!h.write(report, error))
        throw Error(error);
    for (auto &l : report.lines)
        std::cout << l << "\n";
    std::cout << report.presets << " presets in " << report.files << " files under " << path_text(out) << "\n";
    return 0;
}

// ---------------------------------------------------------------- colour temperature
namespace
{
double lobe(double l, double mu, double s1, double s2)
{
    const double t = (l - mu) / (l < mu ? s1 : s2);
    return std::exp(-.5 * t * t);
}
std::array<double, 3> kelvin_linear(double kelvin)
{
    double X = 0, Y = 0, Z = 0;
    for (double l = 380; l <= 780; l += 1)
    {
        const double m = l * 1e-9;
        const double b = 1 / (std::pow(m, 5) * (std::exp(1.4387769e-2 / (m * kelvin)) - 1));
        X += b * (1.056 * lobe(l, 599.8, 37.9, 31.0) + .362 * lobe(l, 442.0, 16.0, 26.7) -
                  .065 * lobe(l, 501.1, 20.4, 26.2));
        Y += b * (.821 * lobe(l, 568.8, 46.9, 40.5) + .286 * lobe(l, 530.9, 16.3, 31.1));
        Z += b * (1.217 * lobe(l, 437.0, 11.8, 36.0) + .681 * lobe(l, 459.0, 26.0, 13.8));
    }
    std::array<double, 3> rgb{3.2404542 * X - 1.5371385 * Y - .4985314 * Z,
                              -.9692660 * X + 1.8760108 * Y + .0415560 * Z,
                              .0556434 * X - .2040259 * Y + 1.0572252 * Z};
    double top = 0;
    for (auto &c : rgb)
    {
        c = std::max(c, 0.);
        top = std::max(top, c);
    }
    if (top > 0)
        for (auto &c : rgb)
            c /= top;
    return rgb;
}
double encode(double c)
{
    return c <= .0031308 ? 12.92 * c : 1.055 * std::pow(c, 1 / 2.4) - .055;
}
double decode(double c)
{
    return c <= .04045 ? c / 12.92 : std::pow((c + .055) / 1.055, 2.4);
}
}
std::array<double, 3> kelvin_to_srgb(double kelvin)
{
    auto rgb = kelvin_linear(std::clamp(kelvin, 500., 100000.));
    for (auto &c : rgb)
        c = encode(c);
    return rgb;
}
double srgb_to_kelvin(std::array<double, 3> srgb)
{
    std::array<double, 3> want;
    double top = 0;
    for (int i = 0; i < 3; ++i)
    {
        want[i] = decode(std::clamp(srgb[i], 0., 1.));
        top = std::max(top, want[i]);
    }
    if (top <= 0)
        return 6500;
    for (auto &c : want)
        c /= top;
    auto distance = [&](double lk) {
        auto k = kelvin_linear(std::exp(lk));
        double d = 0;
        for (int i = 0; i < 3; ++i)
            d += (k[i] - want[i]) * (k[i] - want[i]);
        return d;
    };
    // Coarse scan of log temperature, then golden-section refinement around the best sample.
    const double lo = std::log(1000.), hi = std::log(40000.);
    double best = lo, best_d = distance(lo);
    for (int i = 1; i <= 64; ++i)
    {
        const double t = lo + (hi - lo) * i / 64;
        const double d = distance(t);
        if (d < best_d)
        {
            best_d = d;
            best = t;
        }
    }
    double a = std::max(lo, best - (hi - lo) / 64), b = std::min(hi, best + (hi - lo) / 64);
    const double g = .6180339887498949;
    for (int i = 0; i < 40; ++i)
    {
        const double c = b - g * (b - a), d = a + g * (b - a);
        if (distance(c) < distance(d))
            b = d;
        else
            a = c;
    }
    return std::exp((a + b) * .5);
}
}
