#pragma once
#include "formats/map_document.hpp"
#include "formats/map_entity_output.hpp"
#include "foundation/rb_profile.hpp"
#include <map>
#include <unordered_set>
#include <vector>
#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>

namespace rsr::map::spawn_markers
{
using Rows = std::vector<std::pair<std::string, std::string>>;
// Entity property match: every listed key must equal one of its values.
struct Match
{
    std::vector<std::pair<std::string, std::vector<std::string>>> keys;
    bool operator()(const Entity &e) const
    {
        return !keys.empty() && std::all_of(keys.begin(), keys.end(), [&](const auto &k) {
            return std::find(k.second.begin(), k.second.end(), e.property(k.first)) != k.second.end();
        });
    }
};
// An entity that belongs to a scripted marker, such as its effect, placed with it at `offset`. A companion with a box
// is a brush volume: low and high are the box corners around `offset`.
struct Companion
{
    Vec3 offset;
    Rows rows;
    bool box{};
    Vec3 low{}, high{};
};
// A key that keeps the point in 1 game mode, and the name of that mode.
struct ModeFlag
{
    std::string key, label;
};
struct NoteLine
{
    std::string text, classname, classname_not, flag;
    bool stop{};
};
struct Note
{
    Match match;
    std::vector<NoteLine> lines;
};
struct Playlist
{
    std::string name, mode;
    std::vector<std::string> flags;
};
struct Tower
{
    Vec3 low, high, base_offset, balloon_offset, end_offset;
    std::vector<Vec3> rest;
    Rows start, base, trigger, end, balloon;
    std::string cable_class, cable_script, rest_key, trigger_material;
};
struct SpawnCheck
{
    std::vector<std::string> roles, copied_keys;
    double radius{}, height{}, max_drop{}, min_floor_normal{};
};
// foundation/profiles/rebuild/spawn-markers.json (resource-spawn-markers-v1).
struct Profile
{
    std::vector<std::string> classes, class_prefixes, graph_prefixes, excluded, candidate_editorclasses,
        candidate_key_prefixes, candidate_value_keys, candidate_tokens, team_classes, team_keys;
    std::size_t team_digits{};
    std::vector<ModeFlag> gamemode_flags;
    std::vector<std::pair<std::string, Rows>> scripted;
    std::map<std::string, std::vector<Companion>, std::less<>> companions; // by scripted marker label
    std::string playlist_source, mode_note, notes_fallback;
    std::vector<Playlist> playlists;
    std::map<std::string, std::vector<std::string>, std::less<>> mode_flags;
    std::map<std::string, Match, std::less<>> roles;
    std::vector<Note> notes;
    std::vector<std::pair<std::string, std::string>> key_prefix_notes;
    std::vector<std::pair<Match, std::vector<std::string>>> extra_keys;
    SpawnCheck check;
    Tower tower;
    bool loaded{};
    bool has_flag(const Playlist &p, std::string_view flag) const
    {
        if (std::find(p.flags.begin(), p.flags.end(), flag) != p.flags.end())
            return true;
        const auto m = mode_flags.find(p.mode);
        return m != mode_flags.end() && std::find(m->second.begin(), m->second.end(), flag) != m->second.end();
    }
};
// The loaded profile; defined once in formats/rb_entity_schema_s3.cpp, which calls load_spawn_marker_profile() below. As an inline
// function, every translation unit that included this header compiled the whole loader again.
const Profile &profile();
inline Profile load_spawn_marker_profile()
{
    {
        Profile p;
        const auto *root = rb_profile_json("rebuild/spawn-markers.json");
        if (!root || rb_profile::text(*root, "schema") != "resource-spawn-markers-v1")
            return p;
        using rb_profile::member;
        auto list = [&](const rapidjson::Value *v, const char *key) {
            return rb_profile::strings(member(v, key));
        };
        auto rows = [](const rapidjson::Value *v) {
            Rows out;
            if (v && v->IsArray())
                for (const auto &r : v->GetArray())
                    if (r.IsArray() && r.Size() == 2 && r[0].IsString() && r[1].IsString())
                        out.emplace_back(r[0].GetString(), r[1].GetString());
            return out;
        };
        auto vec = [](const rapidjson::Value *v) {
            Vec3 out{};
            if (v && v->IsArray() && v->Size() == 3 && (*v)[0].IsNumber() && (*v)[1].IsNumber() && (*v)[2].IsNumber())
                out = {(*v)[0].GetDouble(), (*v)[1].GetDouble(), (*v)[2].GetDouble()};
            return out;
        };
        auto match = [](const rapidjson::Value *v) {
            Match m;
            if (v && v->IsObject())
                for (auto i = v->MemberBegin(); i != v->MemberEnd(); ++i)
                {
                    std::vector<std::string> values;
                    if (i->value.IsString())
                        values.emplace_back(i->value.GetString());
                    else
                        values = rb_profile::strings(&i->value);
                    m.keys.emplace_back(i->name.GetString(), std::move(values));
                }
            return m;
        };
        p.classes = list(root, "marker_classes");
        p.class_prefixes = list(root, "marker_class_prefixes");
        p.graph_prefixes = list(root, "graph_class_prefixes");
        p.excluded = list(root, "excluded_classes");
        p.candidate_editorclasses = list(root, "candidate_editorclasses");
        p.candidate_key_prefixes = list(root, "candidate_key_prefixes");
        p.candidate_value_keys = list(root, "candidate_value_keys");
        p.candidate_tokens = list(root, "candidate_value_tokens");
        const auto *team = member(root, "team");
        p.team_classes = list(team, "classes");
        p.team_keys = list(team, "keys");
        if (team)
            p.team_digits = std::size_t(rb_profile::real(*team, "max_digits", 0));
        if (const auto *g = member(root, "gamemode_flags"))
            for (const auto &[key, label] : rows(g))
                p.gamemode_flags.push_back({key, label});
        if (const auto *m = member(root, "scripted_markers"); m && m->IsArray())
            for (const auto &r : m->GetArray())
            {
                const std::string label(rb_profile::text(r, "label"));
                p.scripted.emplace_back(label, rows(member(&r, "rows")));
                if (const auto *all = member(&r, "companions"); all && all->IsArray())
                    for (const auto &c : all->GetArray())
                        p.companions[label].push_back({{rb_profile::real(c, "x", 0), rb_profile::real(c, "y", 0),
                                                        rb_profile::real(c, "z", 0)},
                                                       rows(member(&c, "rows")),
                                                       member(&c, "low") && member(&c, "high"),
                                                       vec(member(&c, "low")),
                                                       vec(member(&c, "high"))});
            }
        p.playlist_source = rb_profile::text(*root, "playlist_source");
        p.mode_note = rb_profile::text(*root, "mode_note");
        p.notes_fallback = rb_profile::text(*root, "notes_fallback");
        if (const auto *m = member(root, "playlists"); m && m->IsArray())
            for (const auto &r : m->GetArray())
                p.playlists.push_back({std::string(rb_profile::text(r, "name")),
                                       std::string(rb_profile::text(r, "mode")), list(&r, "flags")});
        if (const auto *m = member(root, "modes"); m && m->IsObject())
            for (auto i = m->MemberBegin(); i != m->MemberEnd(); ++i)
                p.mode_flags[i->name.GetString()] = list(&i->value, "flags");
        if (const auto *m = member(root, "audit_roles"); m && m->IsObject())
            for (auto i = m->MemberBegin(); i != m->MemberEnd(); ++i)
                p.roles[i->name.GetString()] = match(&i->value);
        if (const auto *m = member(root, "notes"); m && m->IsArray())
            for (const auto &r : m->GetArray())
            {
                Note n{match(member(&r, "match")), {}};
                if (const auto *l = member(&r, "lines"); l && l->IsArray())
                    for (const auto &x : l->GetArray())
                    {
                        const auto *when = member(&x, "when");
                        NoteLine line{std::string(rb_profile::text(x, "text"))};
                        if (when)
                        {
                            line.classname = rb_profile::text(*when, "classname");
                            line.classname_not = rb_profile::text(*when, "classname_not");
                            line.flag = rb_profile::text(*when, "flag");
                        }
                        const auto *stop = member(&x, "stop");
                        line.stop = stop && stop->IsBool() && stop->GetBool();
                        n.lines.push_back(std::move(line));
                    }
                p.notes.push_back(std::move(n));
            }
        if (const auto *m = member(root, "key_prefix_notes"); m && m->IsArray())
            for (const auto &r : m->GetArray())
                p.key_prefix_notes.emplace_back(std::string(rb_profile::text(r, "prefix")),
                                                std::string(rb_profile::text(r, "text")));
        if (const auto *m = member(root, "extra_keys"); m && m->IsArray())
            for (const auto &r : m->GetArray())
                p.extra_keys.emplace_back(match(member(&r, "match")), list(&r, "keys"));
        if (const auto *c = member(root, "spawn_check"))
        {
            p.check.roles = list(c, "roles");
            p.check.copied_keys = list(c, "copied_keys");
            p.check.radius = rb_profile::real(*c, "radius", 0);
            p.check.height = rb_profile::real(*c, "height", 0);
            p.check.max_drop = rb_profile::real(*c, "max_drop", 0);
            p.check.min_floor_normal = rb_profile::real(*c, "min_floor_normal", 0);
        }
        if (const auto *t = member(root, "jump_tower"))
        {
            auto &o = p.tower;
            o.low = vec(member(t, "low"));
            o.high = vec(member(t, "high"));
            o.base_offset = vec(member(t, "base_offset"));
            o.balloon_offset = vec(member(t, "balloon_offset"));
            o.end_offset = vec(member(t, "end_offset"));
            if (const auto *r = member(t, "rest"); r && r->IsArray())
                for (const auto &v : r->GetArray())
                    o.rest.push_back(vec(&v));
            o.start = rows(member(t, "start"));
            o.base = rows(member(t, "base"));
            o.trigger = rows(member(t, "trigger"));
            o.end = rows(member(t, "end"));
            o.balloon = rows(member(t, "balloon"));
            const auto *cable = member(t, "cable");
            if (cable)
            {
                o.cable_class = rb_profile::text(*cable, "classname");
                o.cable_script = rb_profile::text(*cable, "script_name");
            }
            o.rest_key = rb_profile::text(*t, "rest_key");
            o.trigger_material = rb_profile::text(*t, "trigger_material");
        }
        p.loaded = !p.playlists.empty() && !p.check.roles.empty();
        return p;
    }
}
inline bool has_prefix(std::string_view name, const std::vector<std::string> &prefixes)
{
    return std::any_of(prefixes.begin(), prefixes.end(), [&](const auto &x) { return name.starts_with(x); });
}
inline bool listed(std::string_view name, const std::vector<std::string> &names)
{
    return std::find(names.begin(), names.end(), name) != names.end();
}

struct Draft
{
    Entity point;
    std::uint64_t revision{};
    std::string filter, message, new_key;
    std::size_t cursor{};
    int playlist{};
};

inline std::string coordinates(Vec3 p)
{
    std::ostringstream stream;
    stream.imbue(std::locale::classic());
    stream.precision(std::numeric_limits<double>::max_digits10);
    stream << p.x << ' ' << p.y << ' ' << p.z;
    return stream.str();
}

// platform/entities/entity_presets.json uses prop_dynamic with script_name
// jump_tower and survival_lootbin. sh_gamemode_winterexpress.nut:570 looks
// up jump_tower by script name. Search actual records for other conventions.
// Keep brushes, submodels and zipline geometry in their specialized tools.
inline bool candidate(const Entity &e)
{
    if (!e.brushes.empty())
        return false;
    const auto &p = profile();
    const auto name = e.property("classname");
    if (name.empty() || listed(name, p.excluded) || e.property("model").starts_with('*'))
        return false;
    if (listed(name, p.classes) || has_prefix(name, p.class_prefixes))
        return true;
    if (!e.property("script_name").empty() || listed(e.property("editorclass"), p.candidate_editorclasses))
        return true;
    for (const auto &[key, value] : e.properties)
    {
        if (has_prefix(key, p.candidate_key_prefixes))
            return true;
        if (!listed(key, p.candidate_value_keys))
            continue;
        for (const auto &token : p.candidate_tokens)
            if (value.find(token) != std::string::npos)
                return true;
    }
    return false;
}

// Document range checks happen when the edit is applied.
inline bool vector_ok(const std::string &value, bool)
{
    std::istringstream input(value);
    input.imbue(std::locale::classic());
    double component{};
    for (int i = 0; i < 3; ++i)
        if (!(input >> component) || !std::isfinite(component))
            return false;
    input >> std::ws;
    return input.eof();
}

// Source restoration policy in universal_map_spawns.py (profile "team"), not a game limit.
inline std::string team_warning(const Entity &e)
{
    const auto &p = profile();
    if (!listed(e.property("classname"), p.team_classes))
        return {};
    std::string_view first;
    for (const auto &[key, value] : e.properties)
    {
        if (!listed(key, p.team_keys))
            continue;
        if (value.empty() || value.size() > p.team_digits || value.find_first_not_of("0123456789") != std::string::npos)
            return "The team is not a number of up to " + std::to_string(p.team_digits) +
                   " digits. The text stays as it is.";
        if (!first.empty() && first != value)
            return "The team fields name different teams. Give them the same number.";
        first = value;
    }
    return {};
}

// Mirror map_document.cpp finite() and map_bsp_container.cpp entity_text().
// Unknown selection, script and AI keys are opaque. Never normalize their case.
inline std::string validate(const Entity &e)
{
    if (!candidate(e))
        return "Choose a point. This one is made of brushes.";
    std::unordered_set<std::string_view> seen;
    auto encodable = [](std::string_view text) {
        return std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == '"' || c == '\\'; });
    };
    for (const auto &[key, value] : e.properties)
    {
        if (key.empty())
            return "A field has no name. Remove it or name it.";
        if (!encodable(key) || !encodable(value))
            return key + " has a quote, a backslash or a line break. Remove it.";
        if (!seen.insert(key).second && !entity_output::event_key(key))
            return key + " is there twice. Remove 1 of them.";
        if ((key == "origin" || key == "angles") && !vector_ok(value, key == "origin"))
            return key + " needs 3 numbers, such as 0 90 0.";
    }
    if (!seen.contains("origin"))
        return "The point has no position.";
    return {};
}

// The Jump Tower preset in platform/entities/entity_presets.json links its
// base to the balloon through link_to_guid_0 and link_guid. Check the literal
// references in this document. External script resolution is unknown.
inline std::string check_links(const Document &doc, const Entity &point, bool replace)
{
    const auto guid = point.property("link_guid");
    std::unordered_set<std::string_view> targets;
    for (const auto &[key, value] : point.properties)
        if (key.starts_with("link_to_guid_") && !value.empty())
            targets.insert(value);
    if (guid.empty() && targets.empty())
        return {};
    targets.erase(guid);
    for (const auto &e : doc.entities)
    {
        if (replace && e.id == point.id)
            continue;
        for (const auto &[key, value] : e.properties)
        {
            if (key != "link_guid" || value.empty())
                continue;
            if (value == guid)
                return "Another entity has the same link_guid " + guid + ".";
            targets.erase(value);
        }
    }
    if (!targets.empty())
        return "It links to " + std::string(*targets.begin()) + ", which is not in this map.";
    return {};
}

inline bool commit(Editor &editor, Draft &draft, bool replace)
{
    draft.message = validate(draft.point);
    if (!draft.message.empty())
        return false;
    const auto &doc = editor.document();
    if (draft.revision != editor.revision())
    {
        draft.message = "The map changed meanwhile. Select the point again.";
        return false;
    }
    const auto warning = check_links(doc, draft.point, replace);
    Entity point = draft.point;
    if (!replace)
    {
        if (doc.next_id > max_object_id)
        {
            draft.message = "The map has no free object number left.";
            return false;
        }
        point.id = doc.next_id;
    }
    Document next = doc;
    if (replace)
    {
        auto it =
            std::find_if(next.entities.begin(), next.entities.end(), [&](const Entity &e) { return e.id == point.id; });
        if (!point.id || it == next.entities.end() || !candidate(*it) ||
            it->property("classname") != point.property("classname"))
        {
            draft.message = "The point is no longer in the map. Select it again.";
            return false;
        }
        if (*it == point)
        {
            draft.message = "Nothing to change.";
            return false;
        }
        *it = point;
    }
    else
    {
        next.entities.push_back(point);
        ++next.next_id;
    }
    if (!editor.apply_document(std::move(next), draft.message))
        return false;
    editor.select(point.id);
    draft.point = std::move(point);
    draft.revision = editor.revision();
    draft.message = "Changed. Undo takes it back";
    if (!warning.empty())
        draft.message += ". " + warning;
    return true;
}
}
