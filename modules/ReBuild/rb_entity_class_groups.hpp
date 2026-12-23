#pragma once

// Categories for lists of entity classes, derived from the classnames themselves: the first word is the
// category and the second a sub-category ("info_spawnpoint_flag" is under Info, then Spawnpoint).

#include "imgui.h"
#include "engine/ui_kit.hpp"

#include <cctype>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map
{

struct EntityClassRow
{
    std::string_view classname;
    std::string label; // readable name without the words its headers already say
};

struct EntityClassGroup
{
    std::string title;
    std::vector<EntityClassRow> rows;
    std::vector<EntityClassGroup> groups;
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

// names must outlive the result. A word shared by fewer than 2 classes makes no category.
inline std::vector<EntityClassGroup> group_entity_classes(const std::vector<std::string_view> &names)
{
    auto word = [](std::string_view name, std::size_t at) {
        if (at > name.size())
            return std::string();
        std::string out(name.substr(at, name.find('_', at) - at));
        for (auto &c : out)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        return out;
    };
    std::map<std::string, std::vector<std::string_view>> families;
    for (auto name : names)
        families[word(name, 0)].push_back(name);

    std::vector<EntityClassGroup> out;
    EntityClassGroup other{"Other", {}, {}};
    for (const auto &[family, members] : families)
    {
        if (family.empty() || members.size() < 2)
        {
            for (auto name : members)
                other.rows.push_back({name, entity_class_words(name)});
            continue;
        }
        const std::size_t second = family.size() + 1;
        std::map<std::string, std::vector<std::string_view>> subs;
        for (auto name : members)
            subs[word(name, second)].push_back(name);
        EntityClassGroup group{entity_class_words(family), {}, {}};
        for (const auto &[sub, list] : subs)
        {
            // A sub-category holding the whole category would only repeat it.
            const bool fold = !sub.empty() && list.size() > 1 && list.size() < members.size();
            const std::size_t cut = fold ? second + sub.size() + 1 : second;
            EntityClassGroup child{entity_class_words(sub), {}, {}};
            for (auto name : list)
            {
                const auto rest = name.size() > cut ? name.substr(cut) : name;
                (fold ? child : group).rows.push_back({name, entity_class_words(rest)});
            }
            if (fold)
                group.groups.push_back(std::move(child));
        }
        out.push_back(std::move(group));
    }
    if (!other.rows.empty())
        out.push_back(std::move(other));
    return out;
}

inline int count_entity_classes(const EntityClassGroup &group, const auto &visible)
{
    int count = 0;
    for (const auto &row : group.rows)
        count += visible(row) ? 1 : 0;
    for (const auto &child : group.groups)
        count += count_entity_classes(child, visible);
    return count;
}

// Collapsible categories. Searching opens them all; the category holding `current` starts open.
// draw_row(row) draws one visible class. Returns false when nothing is visible.
inline bool draw_entity_class_groups(const std::vector<EntityClassGroup> &groups, bool searching,
                                     std::string_view current, const auto &visible, const auto &draw_row)
{
    bool any = false;
    for (const auto &group : groups)
    {
        const int count = count_entity_classes(group, visible);
        if (!count)
            continue;
        any = true;
        const bool holds =
            !current.empty() &&
            count_entity_classes(group, [&](const EntityClassRow &row) { return row.classname == current; });
        // Search folds keep their own state, so searching never changes what is open while browsing.
        const std::string header = group.title + (searching ? "##found" : "");
        ImGui::PushID(group.title.c_str());
        if (ui::section_header(header.c_str(), count, searching || holds))
        {
            ImGui::Indent();
            for (const auto &row : group.rows)
                if (visible(row))
                {
                    ImGui::PushID(row.classname.data(), row.classname.data() + row.classname.size());
                    draw_row(row);
                    ImGui::PopID();
                }
            draw_entity_class_groups(group.groups, searching, current, visible, draw_row);
            ImGui::Unindent();
        }
        ImGui::PopID();
    }
    return any;
}

} // namespace rsr::map
