// ReBuild panel registry, layout presets (JSON) and the docking recipe. See modules/ReBuild/map_editor_panels.hpp.
#include "modules/ReBuild/map_editor_panels.hpp"
#include "foundation/dialogs.hpp"
#include "foundation/keybindings.hpp"
#include "foundation/core.hpp"
#include "formats/scratch.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include "imgui.h"
#include "imgui_internal.h"
#include "rapidjson/document.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace rsr::map_layout
{
namespace
{
using M = MapPanel;
const PanelInfo panel_table[panel_count] = {
    {M::Viewport,
     "viewport",
     "Viewport",
     "Viewport###rb.viewport",
     "Viewport###rb.viewport.card",
     "",
     {640, 400},
     false},
    {M::Outliner,
     "outliner",
     "Outliner",
     "Outliner###rb.outliner",
     "Outliner###rb.outliner.card",
     "",
     {300, 420},
     true},
    {M::Properties,
     "properties",
     "Properties",
     "Properties###rb.properties",
     "Properties###rb.properties.card",
     "",
     {340, 560},
     true},
    {M::Content, "content", "Content", "Content###rb.content", "Content###rb.content.card", "", {760, 260}, true},
    {M::Tools,
     "tools",
     "Tool settings",
     "Tool settings###rb.tools",
     "Tool settings###rb.tools.card",
     "",
     {340, 560},
     true},
    {M::AssetShelf,
     "asset_shelf",
     "Asset shelf",
     "Asset shelf###rb.asset_shelf",
     "Asset shelf###rb.asset_shelf.card",
     "",
     {760, 120},
     true},
    {M::Orthographic,
     "orthographic",
     "Orthographic",
     "Orthographic###rb.orthographic",
     "Orthographic###rb.orthographic.card",
     "",
     {420, 420},
     true},
    {M::Log, "log", "Output log", "Log###rb.log", "Output log###rb.log.card", "", {560, 200}, true},
    {M::Problems,
     "problems",
     "Build messages",
     "Build messages###rb.problems",
     "Build messages###rb.problems.card",
     "",
     {560, 200},
     true},
    {M::Stats, "stats", "Stats", "Stats###rb.stats", "Stats###rb.stats.card", "", {300, 220}, true},
    {M::Place, "place", "Place", "Place###rb.place", "Place###rb.place.card", "", {280, 480}, true},
    {M::ActivityBar,
     "activity_bar",
     "Activity bar",
     "Activity bar###rb.activity_bar",
     "Activity bar###rb.activity_bar.card",
     "",
     {48, 300},
     false},
    {M::Build, "build", "Build", "Build###rb.build", "Build###rb.build.card", "", {320, 520}, true},
    {M::Picker, "picker", "Picker", "Picker###rb.picker", "Picker###rb.picker.card", "", {760, 470}, true, true},
};
const char *const workspace_names[workspace_count] = {"Layout", "Terrain", "Gameplay", "Lighting", "Build"};
const char *const prop_tab_names[int(PropTab::Count)] = {"Tool",      "Object",  "Material", "Surface", "Terrain",
                                                         "Authoring", "NavMesh", "Lighting", "View",    "Build",
                                                         "Triggers",  "Assets",  "Models",   "Skybox",
                                                         "Notes"};
const char *const arrangement_names[] = {"docked", "floating", "hidden"};
const char *const slot_names[int(Slot::Count)] = {"center", "rail",         "left",  "left_bottom",
                                                  "right",  "right_bottom", "bottom", "under"};

Placement docked(Slot slot, CardRect card = {})
{
    return {Arrangement::Docked, slot, card, false};
}
Placement hidden(Slot slot, CardRect card = {})
{
    return {Arrangement::Hidden, slot, card, false};
}

Preset base(const char *name)
{
    Preset p;
    p.name = name;
    p.builtin = true;
    p.at(M::Viewport) = docked(Slot::Center);
    for (int i = 1; i < panel_count; ++i)
        p.panels[std::size_t(i)] = hidden(Slot::Right);
    p.at(M::Tools) = hidden(Slot::Left, {.02f, .06f, .23f, .78f});
    p.at(M::Outliner).card = {.01f, .02f, .18f, .45f};
    p.at(M::Properties).card = {.79f, .02f, .2f, .72f};
    p.at(M::Content).card = {.2f, .78f, .6f, .2f};
    p.at(M::AssetShelf).card = {.2f, .86f, .6f, .12f};
    p.at(M::Orthographic).card = {.6f, .4f, .3f, .45f};
    p.at(M::Log).card = {.2f, .7f, .5f, .25f};
    p.at(M::Problems).card = {.2f, .7f, .5f, .25f};
    p.at(M::Stats).card = {.8f, .02f, .19f, .25f};
    p.at(M::Place).card = {.01f, .02f, .16f, .7f};
    p.at(M::ActivityBar).card = {0, 0, .03f, .5f};
    p.at(M::Build).card = {.6f, .12f, .2f, .7f};
    p.at(M::Picker) = docked(Slot::Under, {.2f, .5f, .6f, .48f});
    return p;
}
std::vector<Preset> make_builtins()
{
    std::vector<Preset> out;
    { /* Studio (D docked plus E right column): tool rail at the edge, Place left, Outliner over Properties right, Content and Place share one
         tab group. */
        auto p = base("Studio");
        p.bottom_full_width = false;
        p.rail = .05f;
        p.left = .15f;
        p.right = .1f;
        p.bottom = .18f;
        p.right_split = .38f;
        p.at(M::ActivityBar) = docked(Slot::Rail, p.at(M::ActivityBar).card);
        p.at(M::Outliner) = docked(Slot::Right, p.at(M::Outliner).card);
        p.at(M::Properties) = docked(Slot::RightBottom, p.at(M::Properties).card);
        p.at(M::AssetShelf).slot = Slot::Bottom;
        p.at(M::Orthographic).slot = Slot::RightBottom;
        p.at(M::Stats).slot = Slot::RightBottom;
        p.at(M::Place) = docked(Slot::Left, p.at(M::Place).card);
        p.at(M::Outliner).card = {.035f, .14f, .17f, .38f};
        p.at(M::Properties).card = {.82f, .14f, .175f, .46f};
        for (auto panel : {M::Content, M::Log, M::Problems})
            p.at(panel) = docked(Slot::Left, {.01f, .02f, .2f, .96f});
        out.push_back(p);
    }
    { /* Workspace (B): Outliner left, Properties right, content browser at the bottom between them. */
        auto p = base("Workspace");
        p.left = .12f;
        p.right = .16f;
        p.bottom = .22f;
        p.bottom_full_width = false;
        p.at(M::Outliner) = docked(Slot::Left, p.at(M::Outliner).card);
        p.at(M::Properties) = docked(Slot::Right, p.at(M::Properties).card);
        p.at(M::Content) = docked(Slot::Bottom, p.at(M::Content).card);
        p.at(M::Log) = docked(Slot::Bottom, p.at(M::Log).card);
        p.at(M::Problems).slot = Slot::Bottom;
        p.at(M::Orthographic).slot = Slot::Right;
        out.push_back(p);
    }
    { /* Canvas (C): right column with optional translucent cards. */
        auto p = base("Canvas");
        p.right = .22f;
        p.bottom = .18f;
        p.right_split = .4f;
        p.at(M::Outliner) = docked(Slot::Right, p.at(M::Outliner).card);
        p.at(M::Properties) = docked(Slot::RightBottom, p.at(M::Properties).card);
        p.at(M::Content) = docked(Slot::Bottom, p.at(M::Content).card);
        p.at(M::Log).slot = Slot::Bottom;
        out.push_back(p);
    }
    { /* Properties strip (E): Blender-style right column, slim bottom shelf. */
        auto p = base("Properties strip");
        p.right = .22f;
        p.bottom = .12f;
        p.right_split = .32f;
        p.at(M::Outliner) = docked(Slot::Right, p.at(M::Outliner).card);
        p.at(M::Properties) = docked(Slot::RightBottom, p.at(M::Properties).card);
        p.at(M::Content) = docked(Slot::Bottom, p.at(M::Content).card);
        p.at(M::Log).slot = Slot::Bottom;
        out.push_back(p);
    }
    { /* Single sidebar (F): activity bar plus one sidebar; selection details share the sidebar. */
        auto p = base("Single sidebar");
        p.left = .18f;
        p.rail = .025f;
        p.at(M::ActivityBar) = docked(Slot::Rail, p.at(M::ActivityBar).card);
        p.at(M::Outliner) = docked(Slot::Left, p.at(M::Outliner).card);
        p.at(M::Content) = docked(Slot::Left, p.at(M::Content).card);
        p.at(M::Log) = docked(Slot::Left, p.at(M::Log).card);
        p.at(M::Properties) = docked(Slot::Left, {.74f, .02f, .25f, .6f});
        out.push_back(p);
    }
    { /* Workbench (A): tool-centric left column; the orthographic view docks beside the viewport on demand. */
        auto p = base("Workbench");
        p.left = .17f;
        p.right = .26f;
        p.bottom = .16f;
        p.left_split = .45f;
        p.bottom_full_width = false;
        p.at(M::Outliner) = docked(Slot::Left, p.at(M::Outliner).card);
        p.at(M::Properties) = docked(Slot::LeftBottom, p.at(M::Properties).card);
        p.at(M::Orthographic).slot = Slot::Right; /* opt-in: View, Panels, Orthographic */
        p.at(M::Content) = docked(Slot::Bottom, p.at(M::Content).card);
        p.at(M::Log).slot = Slot::Bottom;
        out.push_back(p);
    }
    /* Build and testing share the dock of the selection properties, as their own tab, in every layout. */
    for (auto &p : out)
        p.at(M::Build) = docked(p.at(M::Properties).slot, p.at(M::Build).card);
    return out;
}

struct Session
{
    std::vector<Preset> overrides, user; // overrides of built-ins (same name) and user presets
    std::array<WorkspaceChoice, workspace_count> choices{};
    Workspace workspace = Workspace::Layout;
    bool rebuild = false, loaded = false, file_set = false;
    std::filesystem::path file;
};
Session &session()
{
    static Session s;
    return s;
}

std::string read_text(const std::filesystem::path &p, bool &ok)
{
    std::ifstream in(p, std::ios::binary);
    ok = static_cast<bool>(in);
    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}
bool write_text(const std::filesystem::path &p, const std::string &text, std::string &error)
{
    std::error_code ec;
    if (p.has_parent_path())
        std::filesystem::create_directories(p.parent_path(), ec);
    auto tmp = p;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            error = "Cannot write " + rsr::path_text(p, false);
            return false;
        }
        out << text;
        if (!out)
        {
            error = "Cannot write " + rsr::path_text(p, false);
            return false;
        }
    }
    std::filesystem::rename(tmp, p, ec);
    if (ec)
    {
        std::filesystem::remove(p, ec);
        std::filesystem::rename(tmp, p, ec);
    }
    if (ec)
    {
        error = "Cannot replace " + rsr::path_text(p, false) + ": " + ec.message();
        return false;
    }
    return true;
}

using Writer = rapidjson::PrettyWriter<rapidjson::StringBuffer>;
void write_preset(Writer &w, const Preset &p)
{
    w.Key("name");
    w.String(p.name.c_str());
    w.Key("floating");
    w.Bool(p.floating);
    w.Key("bottom_full_width");
    w.Bool(p.bottom_full_width);
    for (auto [key, value] : {std::pair{"left", p.left},
                              {"right", p.right},
                              {"bottom", p.bottom},
                              {"left_split", p.left_split},
                              {"right_split", p.right_split},
                              {"under", p.under},
                              {"rail", p.rail}})
    {
        w.Key(key);
        w.Double(std::round(double(value) * 10000) / 10000);
    }
    w.Key("tool_rail"); // the preset was saved knowing the rail: a hidden one stays hidden
    w.Bool(true);
    w.Key("panels");
    w.StartObject();
    for (int i = 0; i < panel_count; ++i)
    {
        const auto &pl = p.panels[std::size_t(i)];
        w.Key(panel_table[i].key);
        w.StartObject();
        w.Key("arrangement");
        w.String(arrangement_names[int(pl.arrangement)]);
        w.Key("slot");
        w.String(slot_names[int(pl.slot)]);
        w.Key("card");
        w.StartArray();
        for (float v : {pl.card.x, pl.card.y, pl.card.w, pl.card.h})
            w.Double(std::round(double(v) * 10000) / 10000);
        w.EndArray();
        w.Key("collapsed");
        w.Bool(pl.collapsed);
        w.EndObject();
    }
    w.EndObject();
}
float clampf(const rapidjson::Value &v, float fallback, float lo, float hi)
{
    return v.IsNumber() ? std::clamp(float(v.GetDouble()), lo, hi) : fallback;
}
bool read_preset(const rapidjson::Value &v, Preset &out, std::string &error)
{
    if (!v.IsObject() || !v.HasMember("name") || !v["name"].IsString() || !v["name"].GetStringLength())
    {
        error = "This layout has no name";
        return false;
    }
    Preset p = make_builtins().front();
    p.builtin = false;
    p.name = v["name"].GetString();
    auto num = [&](const char *key, float &field, float lo, float hi) {
        if (v.HasMember(key))
            field = clampf(v[key], field, lo, hi);
    };
    num("left", p.left, .02f, .6f);
    num("right", p.right, .02f, .6f);
    num("bottom", p.bottom, .02f, .6f);
    num("left_split", p.left_split, .05f, .95f);
    num("right_split", p.right_split, .05f, .95f);
    num("rail", p.rail, 0, .4f); // 0: sized from its rows
    num("under", p.under, 0, .9f);
    if (v.HasMember("floating") && v["floating"].IsBool())
        p.floating = v["floating"].GetBool();
    if (v.HasMember("bottom_full_width") && v["bottom_full_width"].IsBool())
        p.bottom_full_width = v["bottom_full_width"].GetBool();
    if (v.HasMember("panels") && v["panels"].IsObject())
        for (auto it = v["panels"].MemberBegin(); it != v["panels"].MemberEnd(); ++it)
        {
            const auto *info = find_panel(it->name.GetString());
            if (!info || !it->value.IsObject())
                continue; /* unknown panels from newer versions are ignored */
            auto &pl = p.at(info->id);
            const auto &o = it->value;
            if (o.HasMember("arrangement") && o["arrangement"].IsString())
                for (int a = 0; a < 3; ++a)
                    if (std::string_view(o["arrangement"].GetString()) == arrangement_names[a])
                        pl.arrangement = Arrangement(a);
            if (o.HasMember("slot") && o["slot"].IsString())
                for (int a = 0; a < int(Slot::Count); ++a)
                    if (std::string_view(o["slot"].GetString()) == slot_names[a])
                        pl.slot = Slot(a);
            if (o.HasMember("card") && o["card"].IsArray() && o["card"].Size() == 4)
            {
                const auto &c = o["card"];
                pl.card = {clampf(c[0], pl.card.x, 0, .98f), clampf(c[1], pl.card.y, 0, .98f),
                           clampf(c[2], pl.card.w, .02f, 1), clampf(c[3], pl.card.h, .02f, 1)};
            }
            if (o.HasMember("collapsed") && o["collapsed"].IsBool())
                pl.collapsed = o["collapsed"].GetBool();
            if ((!info->can_float && pl.arrangement == Arrangement::Floating) ||
                (info->on_demand && pl.arrangement == Arrangement::Hidden))
                pl.arrangement = Arrangement::Docked;
        }
    /* Presets saved before the Build panel existed still get it, beside their properties. */
    if (!v.HasMember("panels") || !v["panels"].IsObject() || !v["panels"].HasMember("build"))
        p.at(M::Build) = docked(p.at(M::Properties).slot, p.at(M::Build).card);
    /* Presets saved before the labelled tool rail existed get it beside their docked Place pane, whose category list it
       replaces. Everything else keeps its saved place. */
    if (!v.HasMember("tool_rail") && p.at(M::Place).arrangement == Arrangement::Docked &&
        p.at(M::ActivityBar).arrangement == Arrangement::Hidden)
    {
        const auto &studio = builtin_presets().front();
        p.at(M::ActivityBar) = docked(studio.at(M::ActivityBar).slot, p.at(M::ActivityBar).card);
        p.rail = 0; // sized from its rows
    }
    p.at(M::Tools).arrangement = Arrangement::Hidden; /* tool settings open inside the Place list */
    p.at(M::Viewport) = docked(Slot::Center);         /* the viewport is always the central node */
    out = std::move(p);
    return true;
}

std::string session_json()
{
    auto &s = session();
    rapidjson::StringBuffer sb;
    Writer w(sb);
    w.SetIndent(' ', 1);
    w.StartObject();
    w.Key("format");
    w.String("rut-map-layouts");
    w.Key("version");
    w.Int(1);
    w.Key("workspace");
    w.String(workspace_names[int(s.workspace)]);
    w.Key("workspaces");
    w.StartObject();
    for (int i = 0; i < workspace_count; ++i)
    {
        w.Key(workspace_names[i]);
        w.StartObject();
        w.Key("preset");
        w.String(s.choices[std::size_t(i)].preset.c_str());
        w.Key("floating");
        w.Bool(s.choices[std::size_t(i)].floating);
        w.EndObject();
    }
    w.EndObject();
    w.Key("presets");
    w.StartArray();
    for (const auto *list : {&s.overrides, &s.user})
        for (const auto &p : *list)
        {
            w.StartObject();
            write_preset(w, p);
            w.EndObject();
        }
    w.EndArray();
    w.EndObject();
    return sb.GetString();
}
void load_session()
{
    auto &s = session();
    if (s.loaded)
        return;
    s.loaded = true;
    if (!s.file_set)
    {
        s.file_set = true;
        const auto &keys = rsr::keys::user_file();
        if (!keys.empty())
            s.file = keys.parent_path() / "resource-map-layouts.json";
    }
    if (s.file.empty())
        return;
    bool ok = false;
    auto text = read_text(s.file, ok);
    if (!ok)
        return;
    rapidjson::Document d;
    d.Parse(text.data(), text.size());
    if (d.HasParseError() || !d.IsObject() || !d.HasMember("format") || !d["format"].IsString() ||
        std::string_view(d["format"].GetString()) != "rut-map-layouts")
        return;
    if (d.HasMember("presets") && d["presets"].IsArray())
        for (const auto &v : d["presets"].GetArray())
        {
            Preset p;
            std::string e;
            if (!read_preset(v, p, e))
                continue;
            if (is_builtin_name(p.name))
                s.overrides.push_back(std::move(p));
            else
                s.user.push_back(std::move(p));
        }
    if (d.HasMember("workspaces") && d["workspaces"].IsObject())
        for (int i = 0; i < workspace_count; ++i)
        {
            if (!d["workspaces"].HasMember(workspace_names[i]))
                continue;
            const auto &o = d["workspaces"][workspace_names[i]];
            if (!o.IsObject())
                continue;
            auto &c = s.choices[std::size_t(i)];
            if (o.HasMember("preset") && o["preset"].IsString())
                c.preset = o["preset"].GetString();
            if (o.HasMember("floating") && o["floating"].IsBool())
                c.floating = o["floating"].GetBool();
        }
    if (d.HasMember("workspace") && d["workspace"].IsString())
        for (int i = 0; i < workspace_count; ++i)
            if (std::string_view(d["workspace"].GetString()) == workspace_names[i])
                s.workspace = Workspace(i);
}
// Set while a tutorial changes the layout: only the user's own choices are written.
bool session_saves_held = false;
void save_session()
{
    auto &s = session();
    if (s.file.empty() || session_saves_held)
        return;
    std::string error;
    write_text(s.file, session_json(), error);
}
Preset *find_mutable(std::vector<Preset> &list, std::string_view name)
{
    for (auto &p : list)
        if (p.name == name)
            return &p;
    return nullptr;
}
void erase_named(std::vector<Preset> &list, std::string_view name)
{
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Preset &p) { return p.name == name; }), list.end());
}
}

void hold_session_saves(bool hold)
{
    session_saves_held = hold;
}
const PanelInfo &panel_info(MapPanel panel)
{
    return panel_table[std::clamp(int(panel), 0, panel_count - 1)];
}
const PanelInfo *find_panel(std::string_view key)
{
    for (const auto &p : panel_table)
        if (key == p.key)
            return &p;
    return nullptr;
}
const char *workspace_name(Workspace w)
{
    return workspace_names[std::clamp(int(w), 0, workspace_count - 1)];
}
const char *prop_tab_name(PropTab t)
{
    return prop_tab_names[std::clamp(int(t), 0, int(PropTab::Count) - 1)];
}
const std::vector<Preset> &builtin_presets()
{
    static const auto list = make_builtins();
    return list;
}
bool is_builtin_name(std::string_view name)
{
    for (const auto &p : builtin_presets())
        if (p.name == name)
            return true;
    return false;
}
bool has_override(std::string_view name)
{
    load_session();
    for (const auto &p : session().overrides)
        if (p.name == name)
            return true;
    return false;
}
std::vector<const Preset *> presets()
{
    load_session();
    auto &s = session();
    std::vector<const Preset *> out;
    for (const auto &b : builtin_presets())
    {
        const Preset *o = nullptr;
        for (const auto &p : s.overrides)
            if (p.name == b.name)
                o = &p;
        out.push_back(o ? o : &b);
    }
    for (const auto &p : s.user)
        out.push_back(&p);
    return out;
}
const Preset *find_preset(std::string_view name)
{
    for (const auto *p : presets())
        if (p->name == name)
            return p;
    return nullptr;
}

std::string export_json(const Preset &p)
{
    rapidjson::StringBuffer sb;
    Writer w(sb);
    w.SetIndent(' ', 1);
    w.StartObject();
    w.Key("format");
    w.String("rut-map-layout");
    w.Key("version");
    w.Int(1);
    write_preset(w, p);
    w.EndObject();
    return sb.GetString();
}
bool import_json(std::string_view json, Preset &out, std::string &error)
{
    rapidjson::Document d;
    d.Parse(json.data(), json.size());
    if (d.HasParseError() || !d.IsObject())
    {
        error = "This file is not a layout";
        return false;
    }
    if (!d.HasMember("format") || !d["format"].IsString() ||
        std::string_view(d["format"].GetString()) != "rut-map-layout")
    {
        error = "This file is not a ReBuild layout";
        return false;
    }
    if (!d.HasMember("version") || !d["version"].IsInt() || d["version"].GetInt() != 1)
    {
        error = "This layout was made by another version of RUT";
        return false;
    }
    return read_preset(d, out, error);
}

Workspace active_workspace()
{
    load_session();
    return session().workspace;
}
void set_workspace(Workspace w)
{
    load_session();
    auto &s = session();
    w = Workspace(std::clamp(int(w), 0, workspace_count - 1));
    if (s.workspace == w)
        return;
    const auto before = s.choices[std::size_t(s.workspace)];
    s.workspace = w;
    const auto &after = s.choices[std::size_t(w)];
    if (before.preset != after.preset)
        s.rebuild = true;
    save_session();
}
const WorkspaceChoice &choice(Workspace w)
{
    load_session();
    return session().choices[std::size_t(std::clamp(int(w), 0, workspace_count - 1))];
}
const Preset &active_preset()
{
    load_session();
    if (const auto *p = find_preset(choice(active_workspace()).preset))
        return *p;
    return builtin_presets().front();
}
void select_preset(std::string_view name)
{
    load_session();
    auto &s = session();
    const auto *p = find_preset(name);
    if (!p)
        return;
    auto &c = s.choices[std::size_t(s.workspace)];
    c.preset = std::string(name);
    s.rebuild = true;
    save_session();
}
void set_floating(bool f)
{
    load_session();
    auto &c = session().choices[std::size_t(session().workspace)];
    if (c.floating == f)
        return;
    c.floating = f;
    save_session();
}
bool floating()
{
    return choice(active_workspace()).floating;
}

bool save_preset(Preset p, std::string &error)
{
    load_session();
    auto &s = session();
    if (p.name.empty())
    {
        error = "Type a name for the layout";
        return false;
    }
    p.at(M::Viewport) = docked(Slot::Center);
    p.builtin = false;
    auto &list = is_builtin_name(p.name) ? s.overrides : s.user;
    if (auto *existing = find_mutable(list, p.name))
        *existing = std::move(p);
    else
        list.push_back(std::move(p));
    save_session();
    return true;
}
bool duplicate_preset(std::string_view name, std::string &error)
{
    const auto *p = find_preset(name);
    if (!p)
    {
        error = "There is no layout named " + std::string(name);
        return false;
    }
    Preset copy = *p;
    std::string base = copy.name + " copy";
    copy.name = base;
    for (int n = 2; find_preset(copy.name); ++n)
        copy.name = base + " " + std::to_string(n);
    const std::string made = copy.name;
    if (!save_preset(std::move(copy), error))
        return false;
    select_preset(made);
    return true;
}
bool rename_preset(std::string_view from, std::string_view to, std::string &error)
{
    load_session();
    auto &s = session();
    if (is_builtin_name(from))
    {
        error = "A built-in layout keeps its name. Duplicate it first";
        return false;
    }
    if (to.empty() || find_preset(to))
    {
        error = "That name is empty or already used";
        return false;
    }
    auto *p = find_mutable(s.user, from);
    if (!p)
    {
        error = "There is no layout named " + std::string(from);
        return false;
    }
    p->name = std::string(to);
    for (auto &c : s.choices)
        if (c.preset == from)
            c.preset = std::string(to);
    save_session();
    return true;
}
bool delete_preset(std::string_view name, std::string &error)
{
    load_session();
    auto &s = session();
    if (is_builtin_name(name))
    {
        error = "A built-in layout cannot be deleted. Reset puts it back";
        return false;
    }
    if (!find_mutable(s.user, name))
    {
        error = "There is no layout named " + std::string(name);
        return false;
    }
    erase_named(s.user, name);
    for (auto &c : s.choices)
        if (c.preset == name)
        {
            c.preset = builtin_presets().front().name;
            c.floating = false;
        }
    s.rebuild = true;
    save_session();
    return true;
}
void reset_preset(std::string_view name)
{
    load_session();
    auto &s = session();
    erase_named(s.overrides, name);
    s.rebuild = true;
    save_session();
}
bool import_file(const std::filesystem::path &path, std::string &error)
{
    bool ok = false;
    auto text = read_text(path, ok);
    if (!ok)
    {
        error = "Cannot read " + rsr::path_text(path, false);
        return false;
    }
    Preset p;
    if (!import_json(text, p, error))
        return false;
    const std::string name = p.name;
    if (!save_preset(std::move(p), error))
        return false;
    select_preset(name);
    return true;
}
bool export_file(const std::filesystem::path &path, std::string_view name, std::string &error)
{
    const auto *p = find_preset(name);
    if (!p)
    {
        error = "There is no layout named " + std::string(name);
        return false;
    }
    return write_text(path, export_json(*p), error);
}
std::filesystem::path pick_file(bool save, std::string_view suggested)
{
    std::wstring name;
    if (save)
    {
        for (char c : suggested)
            name.push_back((c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
                            c == '>' || c == '|')
                               ? L'_'
                               : wchar_t(static_cast<unsigned char>(c)));
        name += L".json";
    }
    return rsr::dialogs::choose_one({.types = L"Layout presets (*.json)\0*.json\0All files\0*.*\0",
                                     .extension = L"json",
                                     .start = name,
                                     .save = save});
}

void request_rebuild()
{
    session().rebuild = true;
}
bool consume_rebuild()
{
    auto &s = session();
    const bool r = s.rebuild;
    s.rebuild = false;
    return r;
}

void build_dock(ImGuiID id, ImVec2 size, const Preset &p)
{
    std::array<bool, int(Slot::Count)> used{};
    for (int i = 0; i < panel_count; ++i)
    {
        const auto &pl = p.panels[std::size_t(i)];
        if (pl.arrangement == Arrangement::Docked)
            used[std::size_t(pl.slot)] = true;
    }
    // Panels that share a dock show 1 of them. A new dock would show the last one added, so the ones in front now are
    // put back in front.
    std::array<ImGuiID, panel_count> front{};
    for (int i = 0; i < panel_count; ++i)
        if (const auto *w = ImGui::FindWindowByName(panel_table[i].window);
            w && w->DockNode && w->DockNode->SelectedTabId == w->TabId)
            front[std::size_t(i)] = w->TabId;
    ImGui::DockBuilderRemoveNode(id);
    ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(id, ImVec2{std::max(size.x, 64.f), std::max(size.y, 64.f)});
    std::array<ImGuiID, int(Slot::Count)> node{};
    ImGuiID center = id;
    float width = 1, height = 1;
    auto split = [&](ImGuiDir dir, float share, float &remaining) {
        const float ratio = std::clamp(share / std::max(remaining, .05f), .02f, .9f);
        remaining -= share;
        ImGuiID out = 0;
        ImGui::DockBuilderSplitNode(center, dir, ratio, &out, &center);
        return out;
    };
    auto u = [&](Slot sl) {
        return used[std::size_t(sl)];
    };
    if (p.bottom_full_width && u(Slot::Bottom))
        node[std::size_t(Slot::Bottom)] = split(ImGuiDir_Down, p.bottom, height);
    if (u(Slot::Rail))
        node[std::size_t(Slot::Rail)] = split(ImGuiDir_Left, p.rail > 0 ? p.rail : Preset{}.rail, width);
    auto column = [&](ImGuiDir dir, float share, Slot top, Slot bottom, float split_top) {
        if (!u(top) && !u(bottom))
            return;
        ImGuiID col = split(dir, share, width);
        if (u(top) && u(bottom))
        {
            ImGuiID lower = 0, upper = 0;
            ImGui::DockBuilderSplitNode(col, ImGuiDir_Down, std::clamp(1 - split_top, .05f, .95f), &lower, &upper);
            node[std::size_t(top)] = upper;
            node[std::size_t(bottom)] = lower;
        }
        else
            node[std::size_t(u(top) ? top : bottom)] = col;
    };
    column(ImGuiDir_Left, p.left, Slot::Left, Slot::LeftBottom, p.left_split);
    column(ImGuiDir_Right, p.right, Slot::Right, Slot::RightBottom, p.right_split);
    if (!p.bottom_full_width && u(Slot::Bottom))
        node[std::size_t(Slot::Bottom)] = split(ImGuiDir_Down, p.bottom, height);
    if (u(Slot::Under))
        node[std::size_t(Slot::Under)] = split(ImGuiDir_Down, p.under > 0 ? p.under : height / 2, height);
    node[std::size_t(Slot::Center)] = center;
    if (p.name == "Studio")
        for (auto slot : {Slot::Left, Slot::Right, Slot::RightBottom, Slot::Bottom})
        {
            auto id = node[std::size_t(slot)];
            if (id)
                if (auto *n = ImGui::DockBuilderGetNode(id))
                    n->SetLocalFlags(n->LocalFlags | ImGuiDockNodeFlags_AutoHideTabBar);
        }
    if (auto *n = ImGui::DockBuilderGetNode(node[std::size_t(Slot::Under)]); n && u(Slot::Under))
        n->SetLocalFlags(n->LocalFlags | ImGuiDockNodeFlags_AutoHideTabBar);
    if (p.bottom_full_width && u(Slot::Bottom))
        if (auto *b = ImGui::DockBuilderGetNode(node[std::size_t(Slot::Bottom)]))
            b->SetLocalFlags(b->LocalFlags | ImGuiDockNodeFlags_AutoHideTabBar);
    if (auto *c = ImGui::DockBuilderGetNode(center))
        c->SetLocalFlags(c->LocalFlags | ImGuiDockNodeFlags_HiddenTabBar);
    if (p.at(M::Content).slot != Slot::Rail)
        if (auto *r = ImGui::DockBuilderGetNode(node[std::size_t(Slot::Rail)]))
            r->SetLocalFlags(r->LocalFlags | ImGuiDockNodeFlags_HiddenTabBar);
    for (int i = 0; i < panel_count; ++i)
    {
        const auto &pl = p.panels[std::size_t(i)];
        if (pl.arrangement == Arrangement::Docked && node[std::size_t(pl.slot)])
        {
            ImGui::DockBuilderDockWindow(panel_table[i].window, node[std::size_t(pl.slot)]);
            if (auto *n = ImGui::DockBuilderGetNode(node[std::size_t(pl.slot)]); n && !n->SelectedTabId)
                n->SelectedTabId = front[std::size_t(i)];
        }
    }
    ImGui::DockBuilderFinish(id);
}

Preset capture(ImGuiID id, const Preset &basis, const std::array<bool, panel_count> &open,
               const std::array<CardRect, panel_count> &cards)
{
    Preset p = basis;
    auto *root = ImGui::DockBuilderGetNode(id);
    if (!root)
        return p;
    const ImRect space{root->Pos, {root->Pos.x + root->Size.x, root->Pos.y + root->Size.y}};
    ImRect center = space;
    if (root->CentralNode)
        center = ImRect{root->CentralNode->Pos,
                        {root->CentralNode->Pos.x + root->CentralNode->Size.x,
                         root->CentralNode->Pos.y + root->CentralNode->Size.y}};
    const float w = std::max(1.f, space.GetWidth()), h = std::max(1.f, space.GetHeight());
    bool any_bottom_full = false, saw_bottom = false;
    std::array<float, int(Slot::Count)> extent{};
    std::array<float, int(Slot::Count)> tall{};
    for (int i = 0; i < panel_count; ++i)
    {
        auto &pl = p.panels[std::size_t(i)];
        const auto &info = panel_table[i];
        if (info.id == M::Viewport)
            continue;
        if (!open[std::size_t(i)])
        {
            if (!info.on_demand)
                pl.arrangement = Arrangement::Hidden;
            continue;
        }
        auto *window = ImGui::FindWindowByName(info.window);
        ImGuiDockNode *node = window ? window->DockNode : nullptr;
        if (!node || !window->DockIsActive)
        {
            pl.arrangement = Arrangement::Floating;
            pl.card = cards[std::size_t(i)];
            if (window && window->WasActive && center.GetWidth() > 0 && center.GetHeight() > 0) // dragged out of its dock
                pl.card = {std::clamp((window->Pos.x - center.Min.x) / center.GetWidth(), 0.f, .98f),
                           std::clamp((window->Pos.y - center.Min.y) / center.GetHeight(), 0.f, .98f),
                           std::clamp(window->SizeFull.x / center.GetWidth(), .02f, 1.f),
                           std::clamp(window->SizeFull.y / center.GetHeight(), .02f, 1.f)};
            continue;
        }
        pl.arrangement = Arrangement::Docked;
        const ImRect r{node->Pos, {node->Pos.x + node->Size.x, node->Pos.y + node->Size.y}};
        const ImVec2 mid = r.GetCenter();
        Slot slot = Slot::Center;
        if (r.Min.y >= center.Max.y - 1)
        {
            // 2 rows can lie below the viewport: Under touches it, Bottom may span the whole width.
            const bool full = r.GetWidth() >= w * .95f,
                       touches = r.Min.y <= center.Max.y + ImGui::GetStyle().DockingSeparatorSize + 2;
            const auto kept = basis.at(info.id).slot;
            slot = kept == Slot::Bottom || kept == Slot::Under ? kept : info.on_demand ? Slot::Under : Slot::Bottom;
            for (const auto *other : node->Windows) // a shared dock is the row of its lasting panels
                for (const auto &row : panel_table)
                    if (!row.on_demand && other->ID == ImHashStr(row.window))
                        slot = Slot::Bottom;
            if (full || !touches)
                slot = Slot::Bottom;
            saw_bottom |= slot == Slot::Bottom;
            any_bottom_full |= slot == Slot::Bottom && full;
        }
        else if (mid.x < center.Min.x)
            slot = basis.at(info.id).slot == Slot::Rail || r.GetWidth() <= std::max(60.f, w * .04f)
                       ? Slot::Rail
                       : (r.Min.y > space.Min.y + 2 ? Slot::LeftBottom : Slot::Left);
        else if (mid.x > center.Max.x)
            slot = r.Min.y > space.Min.y + 2 ? Slot::RightBottom : Slot::Right;
        pl.slot = slot;
        auto &e = extent[std::size_t(slot)];
        e = std::max(e, slot == Slot::Bottom || slot == Slot::Under ? r.GetHeight() / h : r.GetWidth() / w);
        tall[std::size_t(slot)] = std::max(tall[std::size_t(slot)], r.GetHeight());
    }
    auto ratio = [&](Slot a, Slot b, float fallback) {
        return std::max(extent[std::size_t(a)], extent[std::size_t(b)]) > 0
                   ? std::clamp(std::max(extent[std::size_t(a)], extent[std::size_t(b)]), .02f, .6f)
                   : fallback;
    };
    p.left = ratio(Slot::Left, Slot::LeftBottom, p.left);
    p.right = ratio(Slot::Right, Slot::RightBottom, p.right);
    p.bottom = ratio(Slot::Bottom, Slot::Bottom, p.bottom);
    if (extent[std::size_t(Slot::Under)] > 0)
        p.under = std::clamp(extent[std::size_t(Slot::Under)], .02f, .9f);
    if (extent[std::size_t(Slot::Rail)] > 0)
        p.rail = std::clamp(extent[std::size_t(Slot::Rail)], .01f, .4f);
    auto split_of = [&](Slot top, Slot bottom, float fallback) {
        const float a = tall[std::size_t(top)], b = tall[std::size_t(bottom)];
        return a > 0 && b > 0 ? std::clamp(a / (a + b), .05f, .95f) : fallback;
    };
    p.left_split = split_of(Slot::Left, Slot::LeftBottom, p.left_split);
    p.right_split = split_of(Slot::Right, Slot::RightBottom, p.right_split);
    if (saw_bottom)
        p.bottom_full_width = any_bottom_full;
    p.builtin = false;
    return p;
}

void set_user_file(std::filesystem::path path)
{
    auto &s = session();
    s = Session{};
    s.file = std::move(path);
    s.file_set = true;
    load_session();
}
const std::filesystem::path &user_file()
{
    load_session();
    return session().file;
}

int self_test()
{
    auto expect = [](bool ok, const char *what) {
        if (!ok)
            throw std::runtime_error(std::string("map layout self-test: ") + what);
    };
    const auto dir = new_scratch_folder("rut-map-layout-self-test");
    std::error_code ec;
    struct Restore
    {
        Session saved;
        ~Restore() { session() = std::move(saved); }
    } restore{std::move(session())};
    session() = Session{};
    set_user_file(dir / "layouts.json");
    expect(builtin_presets().size() == 6 && builtin_presets().front().name == "Studio", "six built-ins, Studio first");
    expect(builtin_presets().front().at(M::Content).slot == Slot::Left &&
               builtin_presets().front().at(M::Place).slot == Slot::Left,
           "Content shares the Place dock");
    expect(active_preset().name == "Studio" && !floating(), "Studio docked by default");
    for (const auto &p : builtin_presets())
    {
        Preset back;
        std::string e;
        expect(import_json(export_json(p), back, e), "built-in round trip parses");
        expect(std::abs(back.rail - p.rail) < 1e-3f && back.name == p.name && back.floating == p.floating &&
                   std::abs(back.right - p.right) < 1e-3f,
               "built-in round trip keeps fields");
        for (int i = 0; i < panel_count; ++i)
            expect(back.panels[std::size_t(i)].arrangement == p.panels[std::size_t(i)].arrangement &&
                       back.panels[std::size_t(i)].slot == p.panels[std::size_t(i)].slot,
                   "round trip keeps placements");
        expect(p.at(M::Viewport).arrangement == Arrangement::Docked && p.at(M::Viewport).slot == Slot::Center,
               "viewport central");
        if (!p.floating)
        {
            float side = 0;
            bool used[int(Slot::Count)]{};
            for (const auto &pl : p.panels)
                if (pl.arrangement == Arrangement::Docked)
                    used[int(pl.slot)] = true;
            if (used[int(Slot::Rail)])
                side += p.rail;
            if (used[int(Slot::Left)] || used[int(Slot::LeftBottom)])
                side += p.left;
            if (used[int(Slot::Right)] || used[int(Slot::RightBottom)])
                side += p.right;
            expect(1 - side >= .7f - 1e-4f, "viewport width budget");
        }
    }
    { /* Presets saved before the picker existed, or saved with it hidden, open it docked. */
        for (const char *panels : {"{}", "{\"picker\":{\"arrangement\":\"hidden\"}}"})
        {
            Preset p;
            std::string e;
            expect(import_json(std::string("{\"format\":\"rut-map-layout\",\"version\":1,\"name\":\"Old\",\"panels\":") + panels + "}", p, e) &&
                       p.at(M::Picker).arrangement == Arrangement::Docked && p.at(M::Picker).slot == Slot::Under,
                   "older presets dock the picker under the viewport");
        }
    }
    { /* Presets saved before the tool rail get it beside a docked Place pane; a rail hidden since stays hidden. */
        const std::string head = "{\"format\":\"rut-map-layout\",\"version\":1,\"name\":\"Old\",\"left\":0.3,",
                          hidden_bar = "\"panels\":{\"" + std::string(panel_info(M::ActivityBar).key) +
                                       "\":{\"arrangement\":\"hidden\",\"slot\":\"right\"}";
        const std::string place = ",\"" + std::string(panel_info(M::Place).key) + "\":{\"arrangement\":\"";
        Preset p;
        std::string e;
        expect(import_json(head + hidden_bar + "}}", p, e) && p.at(M::ActivityBar).arrangement == Arrangement::Docked &&
                   p.at(M::ActivityBar).slot == Slot::Rail && p.rail == 0 && std::abs(p.left - .3f) < 1e-3f,
               "older presets get the tool rail and keep their widths");
        expect(import_json(head + hidden_bar + place + "hidden\"}}}", p, e) &&
                   p.at(M::ActivityBar).arrangement == Arrangement::Hidden,
               "no rail without a docked Place pane");
        expect(import_json(head + "\"tool_rail\":true," + hidden_bar + "}}", p, e) &&
                   p.at(M::ActivityBar).arrangement == Arrangement::Hidden,
               "a hidden rail stays hidden");
    }
    {
        Preset p;
        std::string e;
        expect(!import_json("{\"format\":\"rut-keybindings\",\"version\":1}", p, e), "rejects foreign json");
        expect(!import_json("nope", p, e), "rejects text");
    }
    std::string e;
    expect(duplicate_preset("Studio", e) && active_preset().name == "Studio copy", "duplicate selects the copy");
    expect(rename_preset("Studio copy", "Mine", e) && active_preset().name == "Mine", "rename follows the workspace");
    expect(!rename_preset("Studio", "X", e), "built-ins keep names");
    {
        Preset p = active_preset();
        p.right = .3f;
        expect(save_preset(p, e), "save");
    }
    set_floating(true);
    set_workspace(Workspace::Terrain);
    expect(active_preset().name == "Studio" && !floating(), "workspaces are independent");
    select_preset("Canvas");
    expect(!floating(), "Canvas respects Docked");
    set_workspace(Workspace::Layout);
    expect(active_preset().name == "Mine" && floating(), "workspace keeps preset and floating");
    expect(export_file(dir / "mine.json", "Mine", e), "export");
    {
        Preset s = *find_preset("Studio");
        s.left = .3f;
        expect(save_preset(s, e) && has_override("Studio"), "override built-in");
        reset_preset("Studio");
        expect(!has_override("Studio") && std::abs(find_preset("Studio")->left - .15f) < 1e-4f, "reset built-in");
    }
    set_user_file(dir / "layouts.json");
    expect(find_preset("Mine") && std::abs(find_preset("Mine")->right - .3f) < 1e-3f &&
               active_preset().name == "Mine" && choice(Workspace::Terrain).preset == "Canvas",
           "reload from file");
    expect(delete_preset("Mine", e) && !find_preset("Mine") && active_preset().name == "Studio",
           "delete falls back to Studio");
    expect(import_file(dir / "mine.json", e) && active_preset().name == "Mine", "import file");
    std::filesystem::remove_all(dir, ec);
    return 0;
}
}
