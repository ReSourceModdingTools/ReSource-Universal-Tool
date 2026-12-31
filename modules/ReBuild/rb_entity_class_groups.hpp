#pragma once

// Groups for lists of entity classes: what the things do, from foundation/profiles/rebuild/entity-purposes.json.

#include "imgui.h"
#include "engine/ui_kit.hpp"
#include "foundation/rb_profile.hpp"

#include <cctype>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace rsr::map
{

// What pictures a class without a model of its own.
struct EntityClassIcon
{
    ui::Icon icon = ui::Icon::Cube;
    bool slash = false;  // crossed out: the class forbids it
    bool volume = false; // the class fills an area, so it is drawn in a box
};
struct EntityClassRow
{
    std::string_view classname;
    std::string label; // the class name in words
    EntityClassIcon icon;
};

struct EntityClassGroup
{
    std::string title;
    std::vector<EntityClassRow> rows;
};

inline std::string entity_class_words(std::string_view text)
{
    std::string out(text);
    for (auto &c : out)
        if (c == '_')
            c = ' ';
    if (!out.empty())
        out[0] = char(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}

struct EntityPurposes
{
    struct Group
    {
        std::string title;
        std::vector<std::pair<std::string, EntityClassIcon>> classes;
    };
    std::vector<Group> groups;
    std::string rest;
    std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> at; // lower case class: group, place in it
};
inline std::string entity_class_lower(std::string_view name)
{
    std::string out(name);
    for (auto &c : out)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
inline const EntityPurposes &entity_purposes()
{
    static const EntityPurposes purposes = [] {
        EntityPurposes p;
        const auto *doc = rb_profile_json("rebuild/entity-purposes.json");
        if (!doc || !doc->IsObject())
            return p;
        p.rest = rb_profile::text(*doc, "rest");
        if (const auto *list = rb_profile::member(doc, "groups"); list && list->IsArray())
            for (const auto &row : list->GetArray())
            {
                EntityPurposes::Group g;
                g.title = rb_profile::text(row, "title");
                const bool volume = rb_profile::text(row, "picture") == "volume";
                if (const auto *classes = rb_profile::member(&row, "classes"); classes && classes->IsObject())
                    for (auto kv = classes->MemberBegin(); kv != classes->MemberEnd(); ++kv)
                    {
                        p.at.try_emplace(entity_class_lower(kv->name.GetString()), p.groups.size(), g.classes.size());
                        auto icon = rb_profile::text(kv->value);
                        const bool slash = icon.starts_with("no ");
                        if (slash)
                            icon.remove_prefix(3);
                        g.classes.push_back({kv->name.GetString(), {ui::icon_named(icon), slash, volume}});
                    }
                p.groups.push_back(std::move(g));
            }
        return p;
    }();
    return purposes;
}
inline EntityClassIcon entity_class_icon(std::string_view classname)
{
    const auto &p = entity_purposes();
    const auto found = p.at.find(entity_class_lower(classname));
    return found == p.at.end() ? EntityClassIcon{}
                               : p.groups[found->second.first].classes[found->second.second].second;
}

// names must outlive the result. Classes the data does not name come last.
inline std::vector<EntityClassGroup> group_entity_classes(const std::vector<std::string_view> &names)
{
    const auto &p = entity_purposes();
    std::unordered_map<std::string, std::string_view> asked;
    EntityClassGroup rest{p.rest, {}};
    for (auto name : names)
    {
        const auto key = entity_class_lower(name);
        if (p.at.contains(key))
            asked.try_emplace(key, name);
        else
            rest.rows.push_back({name, entity_class_words(name), {}});
    }
    std::vector<EntityClassGroup> out;
    for (const auto &g : p.groups)
    {
        EntityClassGroup group{g.title, {}};
        for (const auto &[name, icon] : g.classes)
            if (const auto found = asked.find(entity_class_lower(name)); found != asked.end())
                group.rows.push_back({found->second, entity_class_words(found->second), icon});
        if (!group.rows.empty())
            out.push_back(std::move(group));
    }
    if (!rest.rows.empty())
        out.push_back(std::move(rest));
    return out;
}

// The groups of a class picker, open. draw_row(row) draws 1 visible class. Returns false when nothing is visible.
inline bool draw_entity_class_groups(const std::vector<EntityClassGroup> &groups, bool searching, const auto &visible,
                                     const auto &draw_row)
{
    bool any = false;
    for (const auto &group : groups)
    {
        int count = 0;
        for (const auto &row : group.rows)
            count += visible(row) ? 1 : 0;
        if (!count)
            continue;
        any = true;
        // Search folds keep their own state, so searching never changes what is open while browsing.
        const std::string header = group.title + (searching ? "##found" : "");
        ImGui::PushID(group.title.c_str());
        if (ui::section_header(header.c_str(), count, true))
            for (const auto &row : group.rows)
                if (visible(row))
                {
                    ImGui::PushID(row.classname.data(), row.classname.data() + row.classname.size());
                    draw_row(row);
                    ImGui::PopID();
                }
        ImGui::PopID();
    }
    return any;
}

} // namespace rsr::map
