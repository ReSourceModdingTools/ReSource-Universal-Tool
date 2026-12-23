#pragma once
#include "formats/map_trigger_designer.hpp"
#include "formats/rb_triggers_script.hpp"
#include <algorithm>
#include <array>
#include "formats/rb_triggers_schema.hpp"

namespace rsr::map::rb_triggers
{
using Field = TriggerFieldSpec;
using Kind = TriggerFieldKind;
// Classes, keys and notes come from foundation/profiles/rebuild/triggers.json.
inline bool reusable(Name c)
{
    return trigger_profile().in(c, std::array<Name, 1>{"@multiple"});
}
// Script-shaped volumes (profile script_geometry) cannot be written as box entities.
inline bool draft_only(Name c)
{
    return trigger_profile().geometry(c) != nullptr;
}
inline bool base_trigger(Name c)
{
    return !trigger_profile().in(c, std::array<Name, 1>{"@non_base"});
}
inline bool client_class(Name c)
{
    return trigger_profile().in(c, std::array<Name, 1>{"@client"});
}

inline void extend(std::vector<Field> &v, Name c)
{
    const auto &p = trigger_profile();
    for (const auto &rule : p.native_rules)
    {
        if (!p.match(rule.when, c))
            continue;
        for (const auto &r : rule.rename)
            for (auto &f : v)
                if (f.key == r.key)
                {
                    f.key = f.label = r.to;
                    f.kind = r.kind;
                }
        for (const auto &sc : rule.set_choices)
            for (auto &f : v)
                if (f.key == sc.key)
                {
                    f.choices = p.choices(sc.set);
                    f.description = rule.choice_description;
                }
        for (const auto &f : rule.add)
            add_profile_field(v, f, p.native_description);
        if (rule.schema_fields)
            schema_fields(v, c);
        if (rule.stop)
            return;
    }
}

struct Catalog
{
    std::vector<std::vector<Field>> storage;
    std::vector<TriggerClassSpec> classes;
    explicit Catalog(std::span<const TriggerClassSpec> original)
    {
        const auto &p = trigger_profile();
        auto append = [&](TriggerClassSpec item) {
            auto &fields = storage.emplace_back(item.fields.begin(), item.fields.end());
            extend(fields, item.classname);
            geometry_fields(fields, item.classname);
            item.fields = fields;
            classes.push_back(item);
        };
        // Spans point into storage: reserve every class up front.
        storage.reserve(original.size() + p.set("multiple").size() + p.set("others").size());
        for (auto item : original)
            append(item);
        auto add = [&](Name c, std::span<const Field> fields) {
            if (std::any_of(classes.begin(), classes.end(), [&](auto &x) { return x.classname == c; }))
                return;
            const auto *note = p.note(c);
            const Name description = note && !note->description.empty() ? note->description
                                     : draft_only(c)                    ? p.note_script_geometry
                                     : reusable(c)                      ? p.note_multiple
                                                                        : p.note_default;
            const Name evidence = note && !note->evidence.empty() ? note->evidence : p.note_evidence;
            append({c, c, description, evidence, fields});
        };
        // The family's registered class supplies the touch keys of its aliases.
        const auto family = p.set("multiple");
        if (family.empty())
            return;
        const auto head =
            std::find_if(original.begin(), original.end(), [&](auto &x) { return x.classname == family.front(); });
        if (head == original.end())
            return;
        const auto touch = head->fields;
        const auto script_only = [&](const Field &f) {
            return std::find(p.alias_skip_kinds.begin(), p.alias_skip_kinds.end(), f.kind) !=
                       p.alias_skip_kinds.end() ||
                   p.in(f.key, p.alias_skip_keys);
        };
        for (auto c : family)
        {
            // The alias factory alone does not establish a TriggerInit script binding.
            std::vector<Field> native;
            for (auto &f : touch)
                if (!script_only(f))
                    native.push_back(f);
            add(c, native);
        }
        for (auto c : p.set("others"))
        {
            std::vector<Field> fields;
            for (auto &f : touch)
            {
                if (script_only(f))
                    continue;
                if (f.key == p.wait_key && !p.in(c, p.keep_wait_classes))
                    continue;
                if (!p.filter_prefix.empty() && f.key.starts_with(p.filter_prefix) && !p.match(p.filter_classes, c))
                    continue;
                fields.push_back(f);
            }
            if (client_class(c))
                for (auto &f : touch)
                    if (script_only(f))
                        fields.push_back(f);
            add(c, fields);
        }
    }
};
}
