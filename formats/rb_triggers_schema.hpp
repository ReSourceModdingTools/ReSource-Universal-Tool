#pragma once
#include "formats/map_trigger_designer.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "formats/rb_triggers_profile.hpp"
#include <array>
#include <algorithm>
#include <charconv>

namespace rsr::map::rb_triggers
{
// Link keys: prefix, suffix bytes and lengths come from the entity schema profile
// (link_key). Classes without a server datamap take no link keys.
inline bool link_key(std::string_view classname, std::string_view key)
{
    const auto &link = rb_entity_semantics_s3().link;
    if (link.prefix.empty() || trigger_profile().in(classname, std::array<Name, 1>{"@client"}) ||
        !key.starts_with(link.prefix) || key.size() <= link.prefix.size() ||
        (link.max_key_bytes && key.size() > link.max_key_bytes))
        return false;
    return key.substr(link.prefix.size()).find_first_not_of(link.suffix_charset) == std::string_view::npos;
}
inline bool guid_value(std::string_view value)
{
    if (value.starts_with("0x") || value.starts_with("0X"))
        value.remove_prefix(2);
    const auto digits = rb_entity_semantics_s3().link.value_max_hex_digits;
    if (value.empty() || (digits && value.size() > digits))
        return false;
    std::uint64_t parsed{};
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, parsed, 16);
    return result.ec == std::errc{} && result.ptr == end;
}

inline void add_profile_field(std::vector<TriggerFieldSpec> &v, const ProfileField &f, Name description)
{
    if (f.key.empty() || std::any_of(v.begin(), v.end(), [&](const TriggerFieldSpec &x) { return x.key == f.key; }))
        return;
    const auto &p = trigger_profile();
    v.push_back({f.key, f.key, description, f.value, f.kind, p.minimum(f.kind), p.maximum(f.kind), f.choices});
}

inline void schema_fields(std::vector<TriggerFieldSpec> &v, std::string_view c)
{
    using Kind = TriggerFieldKind;
    const auto &p = trigger_profile();
    const auto add = [&](Name key, Kind kind) {
        add_profile_field(v, {key, kind, p.kind_defaults.contains(kind) ? p.kind_defaults.at(kind) : Name{}},
                          p.schema_description);
    };
    const auto add_all = [&](const std::vector<ProfileField> &fields) {
        for (const auto &f : fields)
            add_profile_field(v, f, p.schema_description);
    };
    const bool client = p.in(c, std::array<Name, 1>{"@client"});
    for (auto key : rb_entity_special_keys_s3())
    {
        if (p.in(key, p.special_key_skip))
            continue;
        if (client && p.in(key, p.client_special_key_skip))
            continue;
        add(key, Kind::Text);
    }
    if (client || p.in(c, std::array<Name, 1>{"@script"}))
    {
        add_profile_field(v, p.script_flag, p.schema_description);
        if (!client)
        {
            const auto all = std::span<const Name>(p.editorclass_handlers);
            const auto choices = p.in(c, p.editorclass_all_classes)
                                     ? all
                                     : all.first((std::min)(p.editorclass_general_count, all.size()));
            if (!p.editorclass_key.empty() && !all.empty())
                add_profile_field(v, {p.editorclass_key, Kind::Choice, all.front(), choices}, p.schema_description);
            add_all(p.script_fields);
            if (auto extra = p.script_class_fields.find(c); extra != p.script_class_fields.end())
                add_all(extra->second);
        }
    }
    if (client)
    {
        add_all(p.client_fields);
        for (auto &f : v)
            if (f.key != p.script_flag.key)
                f.description = p.client_description;
        return;
    }
    // Include inherited and dual key/input descriptors (e.g. SetDamage).
    const auto skip = p.schema_key_skip_by_class.find(c);
    if (auto *cls = rb_find_entity_s3(c))
        for (const auto &f : cls->fields)
        {
            if (!f.is_key() || f.is_output() || p.in(f.name, p.schema_key_skip) ||
                (skip != p.schema_key_skip_by_class.end() && p.in(f.name, skip->second)))
                continue;
            switch (f.type)
            {
            case S3FieldType::Vector3:
                add(f.name, Kind::Vector);
                break;
            case S3FieldType::Boolean:
                add(f.name, Kind::Boolean);
                break;
            case S3FieldType::Byte:
            case S3FieldType::Short:
            case S3FieldType::Integer:
                add(f.name, Kind::Integer);
                break;
            case S3FieldType::Float:
            case S3FieldType::Float16Id:
                add(f.name, Kind::Real);
                break;
            default:
                add(f.name, Kind::Text);
                break;
            }
        }
    if (auto extra = p.class_extra.find(c); extra != p.class_extra.end())
        add_all(extra->second);
}
}
